#pragma once
#include <stdint.h>
#include <string>
#include <vector>

#include "VacuumModel.h"

// The robot vacuum bound to Role::Vacuum: the panel's client for a node of the NMNW type `vacuum`.
//
// The device (today the bridge in devices/nmnw-mi, "Mr. Magoo") publishes, all under the `vacuum:` group:
//
//   vacuum:state              string  idle, charging, charged, cleaning, paused, returning, error, mapping, ...
//   vacuum:battery            int     percent
//   vacuum:problem            string  "none", or one sentence saying what is wrong
//   vacuum:rooms              string  JSON [{"id": 3, "name": "..."}], the rooms people clean
//   vacuum:automations        string  JSON, see VacuumAutomation
//   vacuum:suction            int     1..4
//   vacuum:water_level        int     0..3
//   vacuum:mop_fitted         bool    the mop modes are offered only while true
//   vacuum:low_connectivity   bool    the robot is slow to answer; commands may not reach it (name to be reviewed)
//   vacuum:scenes             string  JSON array of names; used only when there are no automations (older bridge)
//   vacuum:started            event   what it is cleaning
//   vacuum:ended              event   why it ended
//   vacuum:failed             event   what went wrong
//   vacuum:go_vacuum          action  {"scene": "<name>"} optional; no argument cleans everything
//   vacuum:go_rooms           action  {"rooms": "3,9", "mode": "...", "suction": 1..4, "water": 1..3}
//   vacuum:save_automation    action  {"automation": "<JSON of one>"}; without an id it creates one
//   vacuum:del_automation     action  {"id": "..."}
//   vacuum:go_home, vacuum:stop
//
// Subscriptions: the panel reaches the network over ESP-NOW, where the gateway keeps 32 per device. Only what has to
// work without MQTT is bound through the resource manager (state, battery, problem, rooms, automations and the three
// events, plus the owner's manifest). suction, water_level, mop_fitted and scenes are read from the Registry, which
// already receives every state through the panel's `+/resource/+/state` filter.
//
// Whether the controls exist is the device's own statement: its status `types` lists "vacuum" only when the actions are
// declared (see spec types.yaml). Without that the sheet only shows how it is doing.
//
// Actions get no reply on the wire. A command is shown as asked ("Asked it to clean...") until the state moves the
// expected way, or for at most kVacuumAskMs; after that the sheet says it did not react.
//
// LVGL task only, like Bindings. The library writes values on its own task, so strings are copied out under a lock.

enum class VacuumPhase : uint8_t
{
    Unbound,   // no device chosen
    NoData,    // bound, nothing heard yet
    Offline,   // the device says it is offline, or its state stopped being re-advertised
    Docked,    // charging or charged on the dock
    Idle,      // awake, off the dock, not doing anything
    Cleaning,
    Paused,
    Returning, // on its way to the dock
    Busy,      // mapping, updating, remote control: something it is doing on its own
    Error,
    Unknown    // a state word this panel does not know
};

struct VacuumView
{
    VacuumPhase phase = VacuumPhase::Unbound;
    std::string name;     // the device's label (or address)
    std::string headline; // "Resting on its dock", "Cleaning" ...
    std::string detail;   // a second line: "Fully charged", "Charging", the pending ask, or why it is unavailable
    int battery = -1;     // percent, -1 unknown
    bool charging = false;
    bool controls = false; // the device declares the vacuum actions
    bool asking = false;   // a command was sent and the state has not answered yet
    std::vector<VacuumRoom> rooms;
    bool hasAutomations = false; // the device publishes `vacuum:automations`
    std::vector<VacuumAutomation> automations;
    std::vector<std::string> scenes; // only filled without automations
    int suction = 0;                 // 1..4, 0 the device does not say
    int water = 0;                   // 1..3, 0 off or the device does not say
    bool mopFitted = false;
    // TODO(review): "low connectivity" is a misnomer: the robot missed the bridge's last polls.
    bool lowConnectivity = false;
    std::string problem; // what is wrong, in a sentence; empty when nothing is
};

constexpr uint32_t kVacuumAskMs = 20000;

/// Declare the resources to the resource manager. Call once, before startNightMareESP().
void VacuumClient_begin();
/// Point every resource at the bound device. Cheap when nothing changed.
void VacuumClient_applyBindings();
/// Copy the current values into the registry (see Registry_noteValue).
void VacuumClient_mirrorToRegistry();

bool VacuumClient_bound();
/// Everything the card and the sheet draw, computed once.
VacuumView VacuumClient_view();

// Commands. False when nothing was sent (unbound, controls off, or no transport). True is "sent", never "done".
bool VacuumClient_clean(const std::string &scene = std::string());
bool VacuumClient_stop();
bool VacuumClient_goHome();
/// Clean these rooms; `mode` is "vacuum", "mop" or "both". A level of 0 is not sent.
bool VacuumClient_cleanRooms(const std::vector<int> &rooms, const char *mode, int suction, int water);
/// Create (empty id) or change an automation.
bool VacuumClient_saveAutomation(const VacuumAutomation &automation);
bool VacuumClient_deleteAutomation(const std::string &id);

/// Something that happened, to tell the people in the room.
struct VacuumNews
{
    enum class Kind : uint8_t
    {
        Started, // text: what it is cleaning
        Ended,   // text: why
        Error    // text: what is wrong; once per error
    };
    Kind kind = Kind::Started;
    std::string robot;
    std::string text;
};

/// The next thing that happened, if any. Call until it returns false.
bool VacuumClient_takeNews(VacuumNews &news);
