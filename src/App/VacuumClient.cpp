#include "VacuumClient.h"

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <stdlib.h>

#include <ArduinoJson.h>
#include <NightMare.h>

#include "Bindings.h"
#include "Net.h"
#include "Registry.h"
#include "esp_timer.h"

namespace
{
// Resource names from the NMNW `vacuum` type, as the bridge publishes them (devices/nmnw-mi app/nm_client.py).
const char *const ResState = "vacuum:state";
const char *const ResBattery = "vacuum:battery";
const char *const ResProblem = "vacuum:problem";
const char *const ResRooms = "vacuum:rooms";
const char *const ResAutomations = "vacuum:automations";
const char *const ResSuction = "vacuum:suction";
const char *const ResWater = "vacuum:water_level";
const char *const ResMop = "vacuum:mop_fitted";
const char *const ResScenes = "vacuum:scenes";
const char *const EvStarted = "vacuum:started";
const char *const EvEnded = "vacuum:ended";
const char *const EvFailed = "vacuum:failed";
const char *const ActClean = "vacuum:go_vacuum";
const char *const ActHome = "vacuum:go_home";
const char *const ActStop = "vacuum:stop";
const char *const ActRooms = "vacuum:go_rooms";
const char *const ActSave = "vacuum:save_automation";
const char *const ActDelete = "vacuum:delete_automation";

constexpr size_t kEspNowTopicMax = 63; // the ESP-NOW message encoding carries the topic length in 6 bits
constexpr size_t kMaxPendingEvents = 8;

// Strings are written by the library's network task and read by the LVGL task. A std::string read while another task
// assigns it can tear, so the string resources are copied out in their update handler (which runs on the writing task)
// into copies guarded by this mutex. The numbers are single aligned loads, as in AcClient.
std::mutex g_mutex;
std::string g_state, g_rooms, g_problem, g_automations;
std::deque<VacuumNews> g_events; // occurrences not yet handed to the app

// LVGL task only.
VacuumErrorGate g_errors;
std::deque<VacuumNews> g_news;
struct PendingSchedule
{
    bool on;
    uint32_t sinceMs;
};
std::map<std::string, PendingSchedule> g_pendingSchedule; // switches flipped here that the device has not echoed yet

void store(std::string &into, const std::string &value)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    into = value;
}

std::string snapshot(const std::string &from)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return from;
}

void onState(NetValue<std::string> &, const std::string &value) { store(g_state, value); }
void onRooms(NetValue<std::string> &, const std::string &value) { store(g_rooms, value); }
void onProblem(NetValue<std::string> &, const std::string &value) { store(g_problem, value); }
void onAutomations(NetValue<std::string> &, const std::string &value) { store(g_automations, value); }

void queueEvent(VacuumNews::Kind kind, const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_events.size() >= kMaxPendingEvents)
    {
        g_events.pop_front();
    }
    g_events.push_back({kind, std::string(), text});
}

void onStarted(RemoteEvent<std::string> &, const std::string &what) { queueEvent(VacuumNews::Kind::Started, what); }
void onEnded(RemoteEvent<std::string> &, const std::string &why) { queueEvent(VacuumNews::Kind::Ended, why); }
void onFailed(RemoteEvent<std::string> &, const std::string &why) { queueEvent(VacuumNews::Kind::Error, why); }

// Static storage: the resource manager keeps non-owning pointers for the life of the panel.
RemoteSensor<std::string> vacState{ResState};
RemoteSensor<int32_t> vacBattery{ResBattery};
RemoteSensor<std::string> vacProblem{ResProblem};
RemoteSensor<std::string> vacRooms{ResRooms};
RemoteSensor<std::string> vacAutomations{ResAutomations};
RemoteEvent<std::string> vacStarted{EvStarted};
RemoteEvent<std::string> vacEnded{EvEnded};
RemoteEvent<std::string> vacFailed{EvFailed};

const ActionArgMetadata CleanArgs[] = {
    {"scene", NetValueType::STRING, false},
};
RemoteAction vacClean(ActClean, CleanArgs);
RemoteAction vacHome(ActHome);
RemoteAction vacStop(ActStop);
const ActionArgMetadata RoomArgs[] = {
    {"rooms", NetValueType::STRING, true},
    {"mode", NetValueType::STRING, false},
    {"suction", NetValueType::INTEGER, false},
    {"water", NetValueType::INTEGER, false},
};
RemoteAction vacRoomClean(ActRooms, RoomArgs);
const ActionArgMetadata SaveArgs[] = {
    {"automation", NetValueType::STRING, true},
};
RemoteAction vacSave(ActSave, SaveArgs);
const ActionArgMetadata DeleteArgs[] = {
    {"id", NetValueType::STRING, true},
};
RemoteAction vacDelete(ActDelete, DeleteArgs);

std::string g_appliedDevice;
bool g_applied = false;

// The last command, until the state answers it.
enum class Ask : uint8_t
{
    None,
    Clean,
    Stop,
    Home
};
Ask g_ask = Ask::None;
uint32_t g_askMs = 0;
std::string g_askState; // the state word when the command was sent
std::string g_askScene;
bool g_askUnanswered = false; // the last ask timed out without the state moving

uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

VacuumPhase phaseOf(const std::string &s)
{
    if (s == "charging" || s == "charged")
        return VacuumPhase::Docked;
    if (s == "idle")
        return VacuumPhase::Idle;
    if (s == "cleaning")
        return VacuumPhase::Cleaning;
    if (s == "paused")
        return VacuumPhase::Paused;
    if (s == "returning")
        return VacuumPhase::Returning;
    if (s == "error")
        return VacuumPhase::Error;
    if (s == "mapping" || s == "mapping_paused" || s == "updating" || s == "remote")
        return VacuumPhase::Busy;
    return VacuumPhase::Unknown;
}

// Has the state moved the way the last command asked? Any change of state also counts as an answer: the robot did
// something, and the card shows what.
bool answered(const std::string &state)
{
    if (state != g_askState)
    {
        return true;
    }
    switch (g_ask)
    {
    case Ask::Clean:
        return phaseOf(state) == VacuumPhase::Cleaning;
    case Ask::Stop:
        return phaseOf(state) != VacuumPhase::Cleaning;
    case Ask::Home:
        return phaseOf(state) == VacuumPhase::Returning || phaseOf(state) == VacuumPhase::Docked;
    default:
        return true;
    }
}

// "none" is the device saying all is well.
std::string copyProblem()
{
    const std::string problem = snapshot(g_problem);
    return problem == "none" ? std::string() : problem;
}

// A state the panel did not bind, as the Registry heard it; "" when never published or withdrawn.
std::string heard(const std::string &device, const char *resource)
{
    const ResourceState *state = Registry_value(device, resource);
    return state && !state->withdrawn ? state->value : std::string();
}

bool controlsDeclared(const Device *device)
{
    return device != nullptr && std::find(device->types.begin(), device->types.end(), "vacuum") != device->types.end();
}

bool send(Ask what, RemoteAction &action, const std::string &payload, const std::string &scene = std::string())
{
    if (!VacuumClient_bound())
    {
        return false;
    }
    if (!action.invoke(payload))
    {
        return false;
    }
    g_ask = what;
    g_askMs = nowMs();
    g_askState = snapshot(g_state);
    g_askScene = scene;
    g_askUnanswered = false;
    return true;
}
} // namespace

void VacuumClient_begin()
{
    vacState.onUpdate = onState;
    vacRooms.onUpdate = onRooms;
    vacProblem.onUpdate = onProblem;
    vacAutomations.onUpdate = onAutomations;
    vacStarted.onEvent = onStarted;
    vacEnded.onEvent = onEnded;
    vacFailed.onEvent = onFailed;
    gResourcesManager.bindResource(&vacState);
    gResourcesManager.bindResource(&vacBattery);
    gResourcesManager.bindResource(&vacProblem);
    gResourcesManager.bindResource(&vacRooms);
    gResourcesManager.bindResource(&vacAutomations);
    gResourcesManager.bindResource(&vacStarted);
    gResourcesManager.bindResource(&vacEnded);
    gResourcesManager.bindResource(&vacFailed);
    gResourcesManager.bindResource(&vacClean);
    gResourcesManager.bindResource(&vacHome);
    gResourcesManager.bindResource(&vacStop);
    gResourcesManager.bindResource(&vacRoomClean);
    gResourcesManager.bindResource(&vacSave);
    gResourcesManager.bindResource(&vacDelete);
}

void VacuumClient_applyBindings()
{
    const std::string &device = Bindings_get(Role::Vacuum).device;
    if (g_applied && device == g_appliedDevice)
    {
        return;
    }
    g_appliedDevice = device;
    g_applied = true;
    // setSource() drops what was learned from the old device; so do the copies.
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_state.clear();
        g_rooms.clear();
        g_problem.clear();
        g_automations.clear();
        g_events.clear();
    }
    g_errors.reset();
    g_news.clear();
    g_pendingSchedule.clear();
    g_ask = Ask::None;
    g_askUnanswered = false;
    vacState.setSource(device, ResState);
    vacBattery.setSource(device, ResBattery);
    vacProblem.setSource(device, ResProblem);
    vacRooms.setSource(device, ResRooms);
    vacAutomations.setSource(device, ResAutomations);
    vacStarted.setSource(device, EvStarted);
    vacEnded.setSource(device, EvEnded);
    vacFailed.setSource(device, EvFailed);
    vacClean.setSource(device, ActClean);
    vacHome.setSource(device, ActHome);
    vacStop.setSource(device, ActStop);
    vacRoomClean.setSource(device, ActRooms);
    vacSave.setSource(device, ActSave);
    vacDelete.setSource(device, ActDelete);
}

void VacuumClient_mirrorToRegistry()
{
    if (!VacuumClient_bound())
    {
        return;
    }
    const std::string &device = Bindings_get(Role::Vacuum).device;
    const uint32_t now = nowMs();
    if (vacBattery.hasValue())
    {
        Registry_noteValue(device, ResBattery, std::to_string(static_cast<int>(vacBattery.getValue())), now);
    }
    const auto mirror = [&](bool has, const char *resource, const std::string &value) {
        if (has && !value.empty())
        {
            Registry_noteValue(device, resource, value, now);
        }
    };
    mirror(vacState.hasValue(), ResState, snapshot(g_state));
    mirror(vacProblem.hasValue(), ResProblem, snapshot(g_problem));
    mirror(vacRooms.hasValue(), ResRooms, snapshot(g_rooms));
    mirror(vacAutomations.hasValue(), ResAutomations, snapshot(g_automations));
}

bool VacuumClient_bound() { return Bindings_configured(Role::Vacuum); }

VacuumView VacuumClient_view()
{
    VacuumView v;
    if (!VacuumClient_bound())
    {
        v.phase = VacuumPhase::Unbound;
        v.name = "Robot vacuum";
        v.headline = "Not set up";
        v.detail = "Choose which device is the vacuum";
        return v;
    }
    const std::string &address = Bindings_get(Role::Vacuum).device;
    const Device *device = Registry_find(address);
    v.name = device ? Device_displayName(*device) : address;
    v.controls = controlsDeclared(device);

    const std::string state = snapshot(g_state);
    const bool haveState = vacState.hasValue() && !state.empty();
    if (vacBattery.hasValue() && !vacBattery.isStale())
    {
        const int b = static_cast<int>(vacBattery.getValue());
        v.battery = b < 0 ? 0 : (b > 100 ? 100 : b);
    }

    if (v.controls)
    {
        if (vacRooms.hasValue() && !vacRooms.isStale())
        {
            v.rooms = VacuumModel_rooms(snapshot(g_rooms));
        }
        v.hasAutomations = vacAutomations.hasValue() && !vacAutomations.isStale();
        if (v.hasAutomations)
        {
            v.automations = VacuumModel_automations(snapshot(g_automations));
            for (VacuumAutomation &a : v.automations)
            {
                const auto pending = g_pendingSchedule.find(a.id);
                if (pending == g_pendingSchedule.end())
                {
                    continue;
                }
                if (pending->second.on == a.on || nowMs() - pending->second.sinceMs >= kVacuumAskMs)
                {
                    g_pendingSchedule.erase(pending); // echoed, or the device never took it
                }
                else
                {
                    a.on = pending->second.on;
                }
            }
        }
        else
        {
            v.scenes = VacuumModel_scenes(heard(address, ResScenes));
        }
        const int suction = atoi(heard(address, ResSuction).c_str());
        v.suction = suction >= 1 && suction <= 4 ? suction : 0;
        const int water = atoi(heard(address, ResWater).c_str());
        v.water = water >= 1 && water <= 3 ? water : 0;
        const std::string mop = heard(address, ResMop);
        v.mopFitted = mop == "true" || mop == "1";
    }

    const bool offline = (device != nullptr && device->seenStatus && !device->online) || (haveState && vacState.isStale());
    if (offline)
    {
        v.phase = VacuumPhase::Offline;
        v.headline = "Can't be reached";
        v.detail = "The robot is offline";
        v.battery = -1;
        g_ask = Ask::None;
        return v;
    }
    if (!haveState)
    {
        v.phase = VacuumPhase::NoData;
        v.headline = "Waiting for news";
        v.detail = "Nothing heard from it yet";
        return v;
    }

    v.charging = state == "charging";
    v.phase = phaseOf(state);
    switch (v.phase)
    {
    case VacuumPhase::Docked:
        v.headline = "Resting on its dock";
        v.detail = (state == "charged" || v.battery >= 100) ? "Fully charged and ready to go" : "Charging";
        break;
    case VacuumPhase::Idle:
        v.headline = "Waiting off the dock";
        v.detail = "Not cleaning";
        break;
    case VacuumPhase::Cleaning:
        v.headline = "Cleaning";
        v.detail = "Working on the floors";
        break;
    case VacuumPhase::Paused:
        v.headline = "Paused";
        v.detail = "Stopped in the middle of a clean";
        break;
    case VacuumPhase::Returning:
        v.headline = "Heading home";
        v.detail = "On its way to the dock";
        break;
    case VacuumPhase::Busy:
        v.headline = state == "updating" ? "Updating itself" : (state == "remote" ? "Under remote control" : "Mapping the house");
        v.detail = "Busy with something of its own";
        break;
    case VacuumPhase::Error:
        v.headline = "Needs a hand";
        v.detail = "It reported a problem";
        break;
    default:
        v.headline = "Doing something new";
        v.detail = "It says \"" + state + "\"";
        break;
    }

    if (vacProblem.hasValue() && !vacProblem.isStale())
    {
        v.problem = copyProblem();
    }
    if (!v.problem.empty())
    {
        v.headline = "Needs a hand";
        v.detail = v.problem;
    }

    if (g_ask != Ask::None)
    {
        if (answered(state))
        {
            g_ask = Ask::None;
        }
        else if (nowMs() - g_askMs >= kVacuumAskMs)
        {
            g_ask = Ask::None;
            g_askUnanswered = true;
            g_askMs = nowMs();
        }
    }
    if (g_ask != Ask::None)
    {
        v.asking = true;
        v.detail = g_ask == Ask::Clean  ? (g_askScene.empty() ? "Asked it to clean..." : "Asked it to clean " + g_askScene + "...")
                   : g_ask == Ask::Stop ? "Asked it to stop..."
                                        : "Asked it to go home...";
    }
    else if (g_askUnanswered)
    {
        // Shown for a while after the window closed, then the plain state returns.
        if (nowMs() - g_askMs < kVacuumAskMs)
        {
            v.detail = "It did not react. Try again.";
        }
        else
        {
            g_askUnanswered = false;
        }
    }
    return v;
}

// Commands carry "{}" rather than nothing: an empty payload means "deleted" elsewhere on the wire, and the bridge reads
// "{}" as "no arguments".
bool VacuumClient_clean(const std::string &scene)
{
    if (scene.empty())
    {
        return send(Ask::Clean, vacClean, "{}");
    }
    JsonDocument doc;
    doc["scene"] = scene;
    std::string payload;
    serializeJson(doc, payload);
    return send(Ask::Clean, vacClean, payload, scene);
}

bool VacuumClient_cleanRooms(const std::vector<int> &rooms, const char *mode, int suction, int water)
{
    if (rooms.empty())
    {
        return false;
    }
    std::string list;
    for (int id : rooms)
    {
        list += (list.empty() ? "" : ",") + std::to_string(id);
    }
    JsonDocument doc;
    doc["rooms"] = list;
    doc["mode"] = mode;
    if (suction > 0)
    {
        doc["suction"] = suction;
    }
    if (water > 0)
    {
        doc["water"] = water;
    }
    std::string payload;
    serializeJson(doc, payload);
    return send(Ask::Clean, vacRoomClean, payload);
}

bool VacuumClient_saveAutomation(const VacuumAutomation &automation)
{
    if (!VacuumClient_bound())
    {
        return false;
    }
    JsonDocument doc;
    doc["automation"] = VacuumModel_automationJson(automation);
    std::string payload;
    serializeJson(doc, payload);
    if (!vacSave.invoke(payload))
    {
        return false;
    }
    if (!automation.id.empty())
    {
        g_pendingSchedule[automation.id] = {automation.on, nowMs()};
    }
    return true;
}

bool VacuumClient_deleteAutomation(const std::string &id)
{
    if (!VacuumClient_bound() || id.empty())
    {
        return false;
    }
    JsonDocument doc;
    doc["id"] = id;
    std::string payload;
    serializeJson(doc, payload);
    // "<hardware id>/resource/vacuum:delete_automation/invoke" is 64 bytes with this bridge's id, one more than ESP-NOW
    // can carry. That one goes over MQTT.
    const std::string topic = Bindings_get(Role::Vacuum).device + "/resource/" + ActDelete + "/invoke";
    if (topic.size() > kEspNowTopicMax && Net_state().active == NightMare::ConnectionType::ESP_NOW)
    {
        return NightMare::PublishTextOn(NightMare::ConnectionType::MQTT, topic, payload, false);
    }
    return vacDelete.invoke(payload);
}

bool VacuumClient_takeNews(VacuumNews &news)
{
    if (!VacuumClient_bound())
    {
        return false;
    }
    const uint32_t now = nowMs();
    if (vacProblem.hasValue() && !vacProblem.isStale())
    {
        const std::string problem = copyProblem();
        if (g_errors.problem(problem, now))
        {
            g_news.push_back({VacuumNews::Kind::Error, std::string(), problem});
        }
    }
    std::deque<VacuumNews> events;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        events.swap(g_events);
    }
    for (VacuumNews &event : events)
    {
        if (event.kind != VacuumNews::Kind::Error || g_errors.failed(event.text, now))
        {
            g_news.push_back(std::move(event));
        }
    }
    if (g_news.empty())
    {
        return false;
    }
    news = std::move(g_news.front());
    g_news.pop_front();
    const Device *device = Registry_find(Bindings_get(Role::Vacuum).device);
    news.robot = device ? Device_displayName(*device) : "The vacuum";
    return true;
}

bool VacuumClient_stop() { return send(Ask::Stop, vacStop, "{}"); }

bool VacuumClient_goHome() { return send(Ask::Home, vacHome, "{}"); }
