#pragma once
#include <stdint.h>
#include <string>
#include <vector>

// The robot vacuum bound to Role::Vacuum: the panel's client for a node of the NMNW type `vacuum`.
//
// The device (today the Xiaomi bridge in devices/nmnw-mi, "Mr. Magoo") publishes, all under the `vacuum:` group:
//
//   vacuum:state      string  sensor  idle, charging, charged, cleaning, paused, returning, error, mapping, ...
//   vacuum:battery    int     sensor  percent
//   vacuum:charging   bool    sensor  on the dock and charging (absent while the robot reports no dock state)
//   vacuum:scenes     string  sensor  JSON array of the saved routines it can run (only with controls on)
//   vacuum:go_vacuum  action  {"scene": "<name>"} optional; no argument cleans everything
//   vacuum:rooms      string  sensor  JSON [{"id": 3, "name": "..."}] of the rooms on its map (only with controls on)
//   vacuum:go_rooms   action  {"rooms": "[3, 9]", "mode": "vacuum" | "mop" | "both"}
//   vacuum:problem    string  sensor  "none", or a sentence saying what a person should do about it
//   vacuum:go_home    action
//   vacuum:stop       action
//
// Whether the controls exist is the device's own statement: its status `types` lists "vacuum" only when the actions are
// declared (see spec types.yaml). Without that the card is read-only and says so.
//
// Actions get no reply on the wire. A command is shown as asked ("Asking it to clean...") until the state moves the
// expected way, or for at most kVacuumAskMs; after that the card says it did not react, which is the only honest
// statement the panel can make (the bridge may have refused it: low battery, an active fault, a start too soon after
// another).
//
// LVGL task only, like Bindings. The values are scalars or strings read on the LVGL task; the library writes them on
// its own task, so strings are copied out through the library's getters (each call returns a copy).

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

struct VacuumRoom
{
    int id;
    std::string name;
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
    std::vector<std::string> scenes;
    std::vector<VacuumRoom> rooms;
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
/// Clean these rooms; `mode` is "vacuum", "mop" or "both".
bool VacuumClient_cleanRooms(const std::vector<int> &rooms, const char *mode);

/// True once each time the robot reports a new problem, with its name and the sentence.
bool VacuumClient_takeProblem(std::string &name, std::string &text);
