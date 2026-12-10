#include "Stackport.h"

#include <algorithm>
#include <map>
#include <string.h>

#include <ArduinoJson.h>

namespace
{
struct Instance
{
    std::string reason, snapshotAt;
    SpLink link = SpLink::None;
    SpHost host;
    std::vector<SpProject> projects;
    std::vector<SpAction> actions;
    std::vector<SpAlert> alerts;
    bool hasData = false;
};

// Status and state are separate MQTT subscriptions and can arrive in either order.
std::map<std::string, Instance> g_instances;
auto g_selected = g_instances.end();
uint32_t g_revision = 0;

const Instance &selected()
{
    static const Instance empty;
    return g_selected == g_instances.end() ? empty : g_selected->second;
}

// "stackport/<instance>/<rest>": the instance and what follows it, or false.
bool split(const char *topic, std::string &instance, std::string &rest)
{
    static const char kPrefix[] = "stackport/";
    if (strncmp(topic, kPrefix, sizeof(kPrefix) - 1) != 0)
    {
        return false;
    }
    const char *start = topic + sizeof(kPrefix) - 1;
    const char *slash = strchr(start, '/');
    if (!slash || slash == start)
    {
        return false;
    }
    instance.assign(start, slash - start);
    rest.assign(slash + 1);
    return true;
}

std::string text(JsonVariantConst v, size_t max = 80)
{
    const char *s = v.is<const char *>() ? v.as<const char *>() : nullptr;
    return s ? std::string(s, strnlen(s, max)) : std::string();
}

int whole(JsonVariantConst v, int fallback)
{
    return v.is<long>() ? static_cast<int>(v.as<long>()) : fallback;
}

float number(JsonVariantConst v, float fallback)
{
    return v.is<float>() ? v.as<float>() : fallback;
}

int stateRank(const std::string &state)
{
    return state == "down" ? 0 : state == "problem" ? 1 : (state == "paused" || state == "not-deployed") ? 2 : 3;
}

int severityRank(const std::string &severity)
{
    return severity == "critical" ? 0 : severity == "warning" ? 1 : 2;
}

bool parseStatus(Instance &instance, const char *payload, size_t length)
{
    SpLink link = SpLink::None;
    std::string reason, snapshotAt;
    if (length > 0)
    {
        JsonDocument doc;
        if (!deserializeJson(doc, payload, length) && doc.is<JsonObjectConst>())
        {
            const std::string state = text(doc["state"]);
            link = state == "online"       ? SpLink::Online
                   : state == "connecting" ? SpLink::Connecting
                   : state == "stale"      ? SpLink::Stale
                                           : SpLink::Offline; // "offline", and anything this firmware does not know
            reason = text(doc["reason"]);
            snapshotAt = text(doc["snapshotAt"], 40);
        }
    }
    if (link == instance.link && reason == instance.reason && snapshotAt == instance.snapshotAt)
    {
        return false;
    }
    instance.link = link;
    instance.reason = std::move(reason);
    instance.snapshotAt = std::move(snapshotAt);
    return true;
}

SpHost parseHost(JsonVariantConst v)
{
    SpHost host;
    if (v.is<JsonObjectConst>())
    {
        host.valid = true;
        host.cpuPercent = number(v["cpuPercent"], 0);
        host.memPercent = number(v["memPercent"], 0);
        host.diskUsedPct = number(v["diskUsedPct"], 0);
        host.load1 = number(v["load1"], 0);
        host.memUsedMb = whole(v["memUsedMb"], 0);
        host.memTotalMb = whole(v["memTotalMb"], 0);
        host.netRxBps = number(v["netRxBps"], 0);
        host.netTxBps = number(v["netTxBps"], 0);
    }
    return host;
}

std::vector<SpProject> parseProjects(JsonVariantConst v)
{
    std::vector<SpProject> out;
    for (JsonVariantConst row : v.as<JsonArrayConst>())
    {
        SpProject p;
        p.id = whole(row["id"], 0);
        p.name = text(row["name"]);
        if (p.id <= 0 || p.name.empty())
        {
            continue;
        }
        p.group = text(row["group"]);
        p.state = text(row["state"], 16);
        p.health = text(row["health"], 16);
        p.running = whole(row["containers"]["running"], 0);
        p.total = whole(row["containers"]["total"], 0);
        JsonVariantConst traffic = row["traffic"];
        if (traffic.is<JsonObjectConst>())
        {
            p.requests = whole(traffic["requests"], -1);
            p.errorRatePct = number(traffic["errorRatePct"], -1);
            p.p95Ms = number(traffic["p95Ms"], -1);
            // Under 20 requests the percentages are real numbers that Stackport's own alert rules ignore, and so do we.
            if (p.requests < 20)
            {
                p.errorRatePct = -1;
                p.p95Ms = -1;
            }
        }
        out.push_back(std::move(p));
    }
    std::stable_sort(out.begin(), out.end(), [](const SpProject &a, const SpProject &b) {
        const int ra = stateRank(a.state), rb = stateRank(b.state);
        return ra != rb ? ra < rb : a.name < b.name;
    });
    return out;
}

std::vector<SpAction> parseActions(JsonVariantConst v)
{
    std::vector<SpAction> out;
    for (JsonVariantConst row : v.as<JsonArrayConst>())
    {
        SpAction a;
        // The id is a string or a number.
        a.id = row["id"].is<const char *>() ? text(row["id"]) : std::to_string(whole(row["id"], 0));
        a.kind = text(row["kind"], 24);
        a.projectName = text(row["projectName"]);
        a.progress = whole(row["progress"], -1);
        out.push_back(std::move(a));
    }
    return out;
}

std::vector<SpAlert> parseAlerts(JsonVariantConst v)
{
    std::vector<SpAlert> out;
    for (JsonVariantConst row : v.as<JsonArrayConst>())
    {
        SpAlert a;
        a.id = text(row["id"]);
        if (a.id.empty())
        {
            continue;
        }
        a.severity = text(row["severity"], 16);
        a.code = text(row["code"], 40);
        a.subject = text(row["subject"]);
        a.message = text(row["message"], 160);
        a.projectId = whole(row["projectId"], 0);
        out.push_back(std::move(a));
    }
    std::stable_sort(out.begin(), out.end(), [](const SpAlert &a, const SpAlert &b) {
        return severityRank(a.severity) < severityRank(b.severity);
    });
    return out;
}

bool parseState(Instance &instance, const std::string &section, const char *payload, size_t length)
{
    // A zero-length retained message clears the topic: the section is empty, not unknown.
    JsonDocument doc;
    if (length > 0 && deserializeJson(doc, payload, length))
    {
        return false; // malformed: keep what we had
    }
    JsonVariantConst v = doc.as<JsonVariantConst>();
    if (section == "host")
    {
        instance.host = parseHost(v);
    }
    else if (section == "projects")
    {
        instance.projects = parseProjects(v);
    }
    else if (section == "actions")
    {
        instance.actions = parseActions(v);
    }
    else if (section == "alerts")
    {
        instance.alerts = parseAlerts(v);
    }
    else
    {
        return false;
    }
    instance.hasData = true;
    return true;
}
} // namespace

bool Stackport_handle(const NetMessage &message, bool update)
{
    std::string instance, rest;
    if (!split(message.topic, instance, rest))
    {
        return false;
    }
    if (!update)
    {
        return true;
    }

    const auto [entry, inserted] = g_instances.try_emplace(std::move(instance));
    const char *payload = reinterpret_cast<const char *>(message.payload);
    const bool changed = rest == "status" ? parseStatus(entry->second, payload, message.length)
                         : rest.compare(0, 6, "state/") == 0
                               && parseState(entry->second, rest.substr(6), payload, message.length);
    if (!changed)
    {
        if (inserted)
        {
            g_instances.erase(entry);
        }
        return true;
    }

    const auto previous = g_selected;
    if (g_selected == g_instances.end())
    {
        g_selected = entry;
    }
    if (g_selected->second.link != SpLink::Online)
    {
        const auto online = std::find_if(g_instances.begin(), g_instances.end(), [](const auto &item) {
            return item.second.link == SpLink::Online;
        });
        if (online != g_instances.end())
        {
            g_selected = online;
        }
    }
    if (g_selected != previous || g_selected == entry)
    {
        ++g_revision;
    }
    return true;
}

const char *Stackport_linkText(SpLink link)
{
    switch (link)
    {
    case SpLink::Connecting:
        return "connecting";
    case SpLink::Online:
        return "online";
    case SpLink::Stale:
        return "stale";
    case SpLink::Offline:
        return "offline";
    default:
        return "no link";
    }
}

SpLink Stackport_link() { return selected().link; }
const std::string &Stackport_reason() { return selected().reason; }
const std::string &Stackport_snapshotAt() { return selected().snapshotAt; }
const std::string &Stackport_instance()
{
    static const std::string empty;
    return g_selected == g_instances.end() ? empty : g_selected->first;
}
bool Stackport_hasData() { return selected().hasData; }
bool Stackport_live() { return Stackport_link() == SpLink::Online; }
const SpHost &Stackport_host() { return selected().host; }
const std::vector<SpProject> &Stackport_projects() { return selected().projects; }
const std::vector<SpAction> &Stackport_actions() { return selected().actions; }
const std::vector<SpAlert> &Stackport_alerts() { return selected().alerts; }

SpSummary Stackport_summary()
{
    SpSummary s;
    for (const SpProject &p : Stackport_projects())
    {
        if (p.state == "paused" || p.state == "not-deployed")
        {
            ++s.paused;
            continue;
        }
        ++s.counted;
        if (p.state == "down")
        {
            ++s.down;
        }
        else if (p.state == "problem")
        {
            ++s.problem;
        }
        else
        {
            ++s.ready;
        }
    }
    return s;
}

uint32_t Stackport_revision() { return g_revision; }

void Stackport_reset()
{
    g_instances.clear();
    g_selected = g_instances.end();
    ++g_revision;
}
