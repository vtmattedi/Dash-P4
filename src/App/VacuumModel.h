#pragma once
#include <stdint.h>
#include <string>
#include <vector>

// The documents a robot vacuum publishes, as plain data and rules. No LVGL, no ESP-IDF, no NightMare, so the host tests
// cover it; VacuumClient does the talking.

struct VacuumRoom
{
    int id;
    std::string name;
};

/// One entry of `vacuum:automations`.
struct VacuumAutomation
{
    std::string id; // empty: not saved yet
    std::string name;
    std::vector<int> rooms; // may hold ids that `vacuum:rooms` does not list; they are kept when saving
    std::string mode = "vacuum"; // "vacuum", "mop" or "both"
    bool on = false;             // the schedule is switched on
    std::string time;            // "HH:MM", empty without a schedule
    int days = 127;              // bit0 Sunday ... bit6 Saturday
    bool editable = false;       // stored by the bridge: it can be switched, changed and deleted
    int suction = 0;             // 1..4, 0 not set
    int water = 0;               // 1..3, 0 not set
};

/// How many automations of its own the bridge keeps.
constexpr int kVacuumMaxOwnAutomations = 12;

/// `[{"id":3,"name":"..."}]`. Anything malformed is skipped.
std::vector<VacuumRoom> VacuumModel_rooms(const std::string &json);
/// The automations document. Entries without a name are skipped.
std::vector<VacuumAutomation> VacuumModel_automations(const std::string &json);
/// `["name", ...]`, what a bridge without automations publishes as `vacuum:scenes`.
std::vector<std::string> VacuumModel_scenes(const std::string &json);

/// The `automation` argument of `vacuum:save_automation`. No "id" for a new one; "editable" is never sent.
std::string VacuumModel_automationJson(const VacuumAutomation &automation);

/// "Every day 05:05", "Mon Wed Fri 14:00", "Off".
std::string VacuumModel_scheduleText(const VacuumAutomation &automation);

/// Decides when an error is a new one. The same error usually arrives twice, as a `vacuum:problem` sentence and as a
/// `vacuum:failed` event, in either order; only the first of the two should raise the alarm.
class VacuumErrorGate
{
public:
    /// The `vacuum:problem` value, "" for none. True when it is a new error.
    bool problem(const std::string &sentence, uint32_t nowMs);
    /// A `vacuum:failed` occurrence. True when it is a new error.
    bool failed(const std::string &sentence, uint32_t nowMs);
    void reset() { *this = VacuumErrorGate(); }

    static constexpr uint32_t kRepeatMs = 60000; // the same sentence again within this is the same error
    static constexpr uint32_t kPairMs = 5000;    // a differently worded twin from the other source

private:
    bool raise(const std::string &sentence, bool fromEvent, uint32_t nowMs);

    std::string standing_; // what vacuum:problem says now
    std::string told_;     // the last sentence raised
    uint32_t toldMs_ = 0;
    bool toldFromEvent_ = false;
    bool paired_ = true; // the twin of the last one has been absorbed (true while nothing was raised)
};
