#include "VacuumModel.h"

#include <ArduinoJson.h>

namespace
{
constexpr size_t kMaxRooms = 32;
constexpr size_t kMaxAutomations = 24;

int inRange(JsonVariantConst v, int low, int high)
{
    const int n = v.is<int>() ? v.as<int>() : 0;
    return n >= low && n <= high ? n : 0;
}

std::string text(JsonVariantConst v)
{
    return v.is<const char *>() ? std::string(v.as<const char *>()) : std::string();
}

bool validTime(const std::string &t)
{
    if (t.size() != 5 || t[2] != ':')
    {
        return false;
    }
    for (int i : {0, 1, 3, 4})
    {
        if (t[i] < '0' || t[i] > '9')
        {
            return false;
        }
    }
    return (t[0] - '0') * 10 + (t[1] - '0') < 24 && t[3] < '6';
}
} // namespace

std::vector<VacuumRoom> VacuumModel_rooms(const std::string &json)
{
    std::vector<VacuumRoom> rooms;
    JsonDocument doc;
    if (json.empty() || deserializeJson(doc, json))
    {
        return rooms;
    }
    for (JsonVariantConst r : doc.as<JsonArrayConst>())
    {
        if (r["id"].is<int>() && !text(r["name"]).empty() && rooms.size() < kMaxRooms)
        {
            rooms.push_back({r["id"].as<int>(), text(r["name"])});
        }
    }
    return rooms;
}

std::vector<VacuumAutomation> VacuumModel_automations(const std::string &json)
{
    std::vector<VacuumAutomation> list;
    JsonDocument doc;
    if (json.empty() || deserializeJson(doc, json))
    {
        return list;
    }
    for (JsonVariantConst a : doc.as<JsonArrayConst>())
    {
        VacuumAutomation out;
        out.name = text(a["name"]);
        if (out.name.empty() || list.size() >= kMaxAutomations)
        {
            continue;
        }
        // The id is a string in the contract; a number is accepted too.
        out.id = a["id"].is<long long>() ? std::to_string(a["id"].as<long long>()) : text(a["id"]);
        for (JsonVariantConst r : a["rooms"].as<JsonArrayConst>())
        {
            if (r.is<int>())
            {
                out.rooms.push_back(r.as<int>());
            }
        }
        const std::string mode = text(a["mode"]);
        out.mode = mode == "mop" || mode == "both" ? mode : "vacuum";
        out.on = a["on"] | false;
        const std::string time = text(a["time"]);
        out.time = validTime(time) ? time : std::string();
        out.days = a["days"].is<int>() ? (a["days"].as<int>() & 127) : 127;
        out.editable = (a["editable"] | false) && !out.id.empty();
        out.suction = inRange(a["suction"], 1, 4);
        out.water = inRange(a["water"], 1, 3);
        list.push_back(out);
    }
    return list;
}

std::vector<std::string> VacuumModel_scenes(const std::string &json)
{
    std::vector<std::string> scenes;
    JsonDocument doc;
    if (json.empty() || deserializeJson(doc, json))
    {
        return scenes;
    }
    for (JsonVariantConst s : doc.as<JsonArrayConst>())
    {
        if (!text(s).empty() && scenes.size() < kMaxAutomations)
        {
            scenes.push_back(text(s));
        }
    }
    return scenes;
}

std::string VacuumModel_automationJson(const VacuumAutomation &a)
{
    JsonDocument doc;
    if (!a.id.empty())
    {
        doc["id"] = a.id;
    }
    doc["name"] = a.name;
    JsonArray rooms = doc["rooms"].to<JsonArray>();
    for (int id : a.rooms)
    {
        rooms.add(id);
    }
    doc["mode"] = a.mode;
    doc["on"] = a.on && !a.time.empty();
    doc["time"] = a.time;
    doc["days"] = a.days;
    if (a.suction > 0)
    {
        doc["suction"] = a.suction;
    }
    if (a.water > 0)
    {
        doc["water"] = a.water;
    }
    std::string out;
    serializeJson(doc, out);
    return out;
}

std::string VacuumModel_scheduleText(const VacuumAutomation &a)
{
    if (!a.on || a.time.empty() || (a.days & 127) == 0)
    {
        return "Off";
    }
    if ((a.days & 127) == 127)
    {
        return "Every day " + a.time;
    }
    // Monday first; bit0 is Sunday.
    static const char *const kName[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    std::string out;
    for (int i = 1; i <= 7; ++i)
    {
        const int day = i % 7;
        if (a.days & (1 << day))
        {
            out += std::string(kName[day]) + " ";
        }
    }
    return out + a.time;
}

bool VacuumErrorGate::problem(const std::string &sentence, uint32_t nowMs)
{
    if (sentence == standing_)
    {
        return false;
    }
    standing_ = sentence;
    return !sentence.empty() && raise(sentence, false, nowMs);
}

bool VacuumErrorGate::failed(const std::string &sentence, uint32_t nowMs)
{
    if (sentence.empty() || (sentence == told_ && sentence == standing_))
    {
        return false;
    }
    return raise(sentence, true, nowMs);
}

bool VacuumErrorGate::raise(const std::string &sentence, bool fromEvent, uint32_t nowMs)
{
    const uint32_t age = nowMs - toldMs_;
    if (!told_.empty() && sentence == told_ && age < kRepeatMs)
    {
        paired_ = paired_ || fromEvent != toldFromEvent_;
        return false;
    }
    if (!paired_ && fromEvent != toldFromEvent_ && age < kPairMs)
    {
        paired_ = true;
        return false;
    }
    told_ = sentence;
    toldMs_ = nowMs;
    toldFromEvent_ = fromEvent;
    paired_ = false;
    return true;
}
