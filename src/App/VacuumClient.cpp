#include "VacuumClient.h"

#include <algorithm>
#include <mutex>

#include <ArduinoJson.h>
#include <NightMare.h>

#include "Bindings.h"
#include "Registry.h"
#include "esp_timer.h"

namespace
{
// Resource names from the NMNW `vacuum` type, as the Xiaomi bridge publishes them (devices/nmnw-mi app/nm_client.py).
const char *const ResState = "vacuum:state";
const char *const ResBattery = "vacuum:battery";
const char *const ResCharging = "vacuum:charging";
const char *const ResScenes = "vacuum:scenes";
const char *const ActClean = "vacuum:go_vacuum";
const char *const ActHome = "vacuum:go_home";
const char *const ActStop = "vacuum:stop";
const char *const ResRooms = "vacuum:rooms";
const char *const ResProblem = "vacuum:problem";
const char *const ActRooms = "vacuum:go_rooms";

// Strings are written by the library's network task and read by the LVGL task. A std::string read while another task
// assigns it can tear, so the two string resources are copied out in their update handler (which runs on the writing
// task) into copies guarded by this mutex. The numbers are single aligned loads, as in AcClient.
std::mutex g_mutex;
std::string g_state, g_scenes, g_rooms, g_problem;
std::string g_toldProblem; // the problem already announced; LVGL task only

void onState(NetValue<std::string> &, const std::string &value)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_state = value;
}

void onScenes(NetValue<std::string> &, const std::string &value)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_scenes = value;
}

void onRooms(NetValue<std::string> &, const std::string &value)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_rooms = value;
}

void onProblem(NetValue<std::string> &, const std::string &value)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_problem = value;
}

// Static storage: the resource manager keeps non-owning pointers for the life of the panel.
RemoteSensor<std::string> vacState{ResState};
RemoteSensor<int32_t> vacBattery{ResBattery};
RemoteSensor<bool> vacCharging{ResCharging};
RemoteSensor<std::string> vacScenes{ResScenes};
RemoteSensor<std::string> vacRooms{ResRooms};
RemoteSensor<std::string> vacProblem{ResProblem};

const ActionArgMetadata CleanArgs[] = {
    {"scene", NetValueType::STRING, false},
};
RemoteAction vacClean(ActClean, CleanArgs);
RemoteAction vacHome(ActHome);
RemoteAction vacStop(ActStop);
const ActionArgMetadata RoomArgs[] = {
    {"rooms", NetValueType::STRING, true},
    {"mode", NetValueType::STRING, false},
};
RemoteAction vacRoomClean(ActRooms, RoomArgs);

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

std::string copyState()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_state;
}

std::string copyScenes()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_scenes;
}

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

std::string copyRooms()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_rooms;
}

// "none" is the device saying all is well.
std::string copyProblem()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_problem == "none" ? std::string() : g_problem;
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
    g_askState = copyState();
    g_askScene = scene;
    g_askUnanswered = false;
    return true;
}
} // namespace

void VacuumClient_begin()
{
    vacState.onUpdate = onState;
    vacScenes.onUpdate = onScenes;
    vacRooms.onUpdate = onRooms;
    vacProblem.onUpdate = onProblem;
    gResourcesManager.bindResource(&vacRooms);
    gResourcesManager.bindResource(&vacProblem);
    gResourcesManager.bindResource(&vacRoomClean);
    gResourcesManager.bindResource(&vacState);
    gResourcesManager.bindResource(&vacBattery);
    gResourcesManager.bindResource(&vacCharging);
    gResourcesManager.bindResource(&vacScenes);
    gResourcesManager.bindResource(&vacClean);
    gResourcesManager.bindResource(&vacHome);
    gResourcesManager.bindResource(&vacStop);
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
        g_scenes.clear();
        g_rooms.clear();
        g_problem.clear();
    }
    g_toldProblem.clear();
    vacRooms.setSource(device, ResRooms);
    vacProblem.setSource(device, ResProblem);
    vacRoomClean.setSource(device, ActRooms);
    g_ask = Ask::None;
    g_askUnanswered = false;
    vacState.setSource(device, ResState);
    vacBattery.setSource(device, ResBattery);
    vacCharging.setSource(device, ResCharging);
    vacScenes.setSource(device, ResScenes);
    vacClean.setSource(device, ActClean);
    vacHome.setSource(device, ActHome);
    vacStop.setSource(device, ActStop);
}

void VacuumClient_mirrorToRegistry()
{
    if (!VacuumClient_bound())
    {
        return;
    }
    const std::string &device = Bindings_get(Role::Vacuum).device;
    const uint32_t now = nowMs();
    const std::string state = copyState();
    if (vacState.hasValue() && !state.empty())
    {
        Registry_noteValue(device, ResState, state, now);
    }
    if (vacBattery.hasValue())
    {
        Registry_noteValue(device, ResBattery, std::to_string(static_cast<int>(vacBattery.getValue())), now);
    }
    if (vacCharging.hasValue())
    {
        Registry_noteValue(device, ResCharging, vacCharging.getValue() ? "true" : "false", now);
    }
    const std::string scenes = copyScenes();
    if (vacScenes.hasValue() && !scenes.empty())
    {
        Registry_noteValue(device, ResScenes, scenes, now);
    }
    const std::string rooms = copyRooms();
    if (vacRooms.hasValue() && !rooms.empty())
    {
        Registry_noteValue(device, ResRooms, rooms, now);
    }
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

    const std::string state = copyState();
    const bool haveState = vacState.hasValue() && !state.empty();
    if (vacBattery.hasValue() && !vacBattery.isStale())
    {
        const int b = static_cast<int>(vacBattery.getValue());
        v.battery = b < 0 ? 0 : (b > 100 ? 100 : b);
    }
    v.charging = vacCharging.hasValue() && !vacCharging.isStale() && vacCharging.getValue();

    if (v.controls)
    {
        JsonDocument doc;
        const std::string scenes = copyScenes();
        if (vacScenes.hasValue() && !vacScenes.isStale() && !scenes.empty() && !deserializeJson(doc, scenes))
        {
            for (JsonVariantConst s : doc.as<JsonArrayConst>())
            {
                if (s.is<const char *>() && v.scenes.size() < 6)
                {
                    v.scenes.emplace_back(s.as<const char *>());
                }
            }
        }
        JsonDocument roomDoc;
        const std::string rooms = copyRooms();
        if (vacRooms.hasValue() && !vacRooms.isStale() && !rooms.empty() && !deserializeJson(roomDoc, rooms))
        {
            for (JsonVariantConst r : roomDoc.as<JsonArrayConst>())
            {
                if (r["id"].is<int>() && r["name"].is<const char *>() && v.rooms.size() < 24)
                {
                    v.rooms.push_back({r["id"].as<int>(), r["name"].as<const char *>()});
                }
            }
        }
    }

    const bool offline = (device != nullptr && device->seenStatus && !device->online) || (haveState && vacState.isStale());
    if (offline)
    {
        v.phase = VacuumPhase::Offline;
        v.headline = "Can't be reached";
        v.detail = "Its bridge or the robot is offline";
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
        v.detail = "It reported a problem; check it in the Xiaomi app";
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
            v.detail = "It did not react. It may be busy, low on battery or blocked.";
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

bool VacuumClient_cleanRooms(const std::vector<int> &rooms, const char *mode)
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
    std::string payload;
    serializeJson(doc, payload);
    return send(Ask::Clean, vacRoomClean, payload);
}

bool VacuumClient_takeProblem(std::string &name, std::string &text)
{
    if (!VacuumClient_bound() || !vacProblem.hasValue())
    {
        return false;
    }
    const std::string problem = copyProblem();
    if (problem == g_toldProblem)
    {
        return false;
    }
    g_toldProblem = problem;
    if (problem.empty())
    {
        return false;
    }
    const std::string &address = Bindings_get(Role::Vacuum).device;
    const Device *device = Registry_find(address);
    name = device ? Device_displayName(*device) : "The vacuum";
    text = problem;
    return true;
}

bool VacuumClient_stop() { return send(Ask::Stop, vacStop, "{}"); }

bool VacuumClient_goHome() { return send(Ask::Home, vacHome, "{}"); }
