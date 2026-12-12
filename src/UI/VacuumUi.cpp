#include "VacuumUi.h"

#include <algorithm>
#include <stdio.h>
#include <string>
#include <vector>

#include "App/Notifications.h"
#include "Alarm.h"
#include "Assets/Icons.h"
#include "Bind.h"
#include "Drawer.h"
#include "Modal.h"
#include "Theme.h"
#include "VacuumEditor.h"
#include "VacuumWidgets.h"

namespace
{
// --- Shared bits ---------------------------------------------------------------------------------------------------

lv_color_t batteryColour(int percent)
{
    if (percent < 15)
        return UI_COL_DANGER;
    if (percent < 30)
        return UI_COL_WARN;
    return UI_COL_OK;
}

lv_obj_t *makeBar(lv_obj_t *parent, int32_t width, int32_t height)
{
    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, width, height);
    lv_bar_set_range(bar, 0, 100);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, UI_COL_SURFACE_HI, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(bar, UI_COL_OK, LV_PART_INDICATOR);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    return bar;
}

// Set a bar's value and colour only when they changed (each set repaints it).
void paintBar(lv_obj_t *bar, int percent, int &shownPercent, uint32_t &shownColour)
{
    const int value = percent < 0 ? 0 : percent;
    if (value != shownPercent)
    {
        shownPercent = value;
        lv_bar_set_value(bar, value, LV_ANIM_OFF);
    }
    const lv_color_t colour = batteryColour(percent);
    const uint32_t packed = lv_color_to_u32(colour);
    if (packed != shownColour)
    {
        shownColour = packed;
        lv_obj_set_style_bg_color(bar, colour, LV_PART_INDICATOR);
    }
}

std::string batteryText(const VacuumView &v)
{
    if (v.battery < 0)
        return "--";
    char buf[24];
    snprintf(buf, sizeof(buf), "%s%d%%", v.charging ? LV_SYMBOL_CHARGE " " : "", v.battery);
    return buf;
}

// The card has room for a few words only.
const char *shortState(const VacuumView &v)
{
    if (v.asking)
        return "Asked...";
    if (!v.problem.empty())
        return "Needs a hand";
    if (v.lowConnectivity)
        return "Slow to answer";
    switch (v.phase)
    {
    case VacuumPhase::Unbound:
        return "Tap to set up";
    case VacuumPhase::NoData:
        return "No news yet";
    case VacuumPhase::Offline:
        return "Offline";
    case VacuumPhase::Docked:
        return v.charging || v.battery < 100 ? "Charging" : "On its dock";
    case VacuumPhase::Idle:
        return "Off the dock";
    case VacuumPhase::Cleaning:
        return "Cleaning";
    case VacuumPhase::Paused:
        return "Paused";
    case VacuumPhase::Returning:
        return "Heading home";
    case VacuumPhase::Busy:
        return "Busy";
    case VacuumPhase::Error:
        return "Needs a hand";
    default:
        return "Unusual state";
    }
}

void notifyNotSent()
{
    Notify(NotifySeverity::Warn, "vacuum", "Vacuum", "Not sent: no network transport is connected");
}

// --- The card ------------------------------------------------------------------------------------------------------

lv_obj_t *g_card, *g_cardName, *g_cardState, *g_cardBar, *g_cardBattery;
int g_cardPercent = -2;
uint32_t g_cardColour = 0;

void onCard(lv_event_t *)
{
    Drawer_close();
    VacuumSheet_open();
}

// --- The sheet -----------------------------------------------------------------------------------------------------

ModalId g_sheet = 0;
lv_timer_t *g_sheetTimer = nullptr;
lv_obj_t *g_name, *g_headline, *g_detail, *g_bar, *g_battery, *g_controls;
int g_sheetPercent = -2;
uint32_t g_sheetColour = 0;
std::string g_controlsKey; // what the button area was built for

// What has been picked for the next clean. Kept while the panel runs, so a rebuild (or reopening) does not lose it.
std::vector<int> g_rooms;
int g_suction = -1, g_water = 0; // 0 is off; suction -1: not chosen yet, follow what the robot is set to
bool g_mopFitted = false;
int g_shownSuction = 0, g_shownWater = 0;
lv_obj_t *g_start;
std::vector<VacuumRoom> g_shownRooms;

void sent(bool ok)
{
    if (!ok)
    {
        notifyNotSent();
    }
}

// The picked rooms the robot still lists.
std::vector<int> pickedRooms()
{
    std::vector<int> ids;
    for (const VacuumRoom &room : g_shownRooms)
    {
        if (std::find(g_rooms.begin(), g_rooms.end(), room.id) != g_rooms.end())
        {
            ids.push_back(room.id);
        }
    }
    return ids;
}

// Water counts only with the mop on the robot.
int pickedWater() { return g_mopFitted ? g_water : 0; }

// What the Start button says, and whether there is enough picked to press it.
void paintPicks()
{
    const size_t count = pickedRooms().size();
    const bool anything = g_suction > 0 || pickedWater() > 0;
    std::string text = count == 0 ? "Pick rooms" : "Pick vacuum or mop";
    if (count > 0 && anything)
    {
        text = LV_SYMBOL_PLAY "   Start: " + std::to_string(count) + (count == 1 ? " room" : " rooms");
        lv_obj_remove_state(g_start, LV_STATE_DISABLED);
    }
    else
    {
        lv_obj_add_state(g_start, LV_STATE_DISABLED);
    }
    lv_label_set_text(lv_obj_get_child(g_start, 0), text.c_str());
}

void startRooms()
{
    const std::vector<int> ids = pickedRooms();
    const int suction = g_suction > 0 ? g_suction : 0;
    const int water = pickedWater();
    if (ids.empty() || (suction == 0 && water == 0))
    {
        return;
    }
    sent(VacuumClient_cleanRooms(ids, VacuumWidgets_mode(suction, water), suction, water));
}

// One tap runs it: every routine.
void addRoutines(const VacuumView &v, int32_t full)
{
    std::vector<std::string> names = v.scenes;
    for (const VacuumAutomation &a : v.automations)
    {
        names.push_back(a.name);
    }
    if (names.empty())
    {
        return;
    }
    VacuumWidgets_heading(g_controls, "Routines");
    lv_obj_t *grid = Theme_row(g_controls, full, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, 10, 0);
    const int32_t width = (full - 20) / 3;
    const auto add = [&](const std::string &label, Tone tone, std::function<void()> run) {
        lv_obj_t *button = Theme_actionButton(grid, label.c_str(), width, 68, tone, std::move(run));
        lv_obj_t *text = lv_obj_get_child(button, 0);
        lv_obj_set_width(text, width - 16);
        lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
        lv_obj_set_height(text, lv_font_get_line_height(UI_FONT_L));
        lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    };
    for (const std::string &name : names)
    {
        add(LV_SYMBOL_PLAY "  " + name, Tone::Neutral, [name] { sent(VacuumClient_clean(name)); });
    }
}

void addRoomClean(const VacuumView &v, int32_t full)
{
    VacuumWidgets_heading(g_controls, "Custom");
    VacuumWidgets_rooms(g_controls, full, v.rooms, &g_rooms, paintPicks);
    g_mopFitted = v.mopFitted;
    if (g_suction < 0)
        g_suction = g_shownSuction ? g_shownSuction : 2;
    VacuumWidgets_suction(g_controls, full, &g_suction, paintPicks, v.mopFitted);
    if (v.mopFitted)
    {
        VacuumWidgets_water(g_controls, full, &g_water, paintPicks);
    }
    g_start = Theme_actionButton(g_controls, "", full, 64, Tone::Accent, startRooms);
    lv_obj_set_style_text_font(g_start, UI_FONT_L, 0);
    paintPicks();
    if (v.asking)
        lv_obj_add_state(g_start, LV_STATE_DISABLED);
}

// The last resort, under everything that picks what to clean.
void addWholeHouse(const VacuumView &v, int32_t full)
{
    lv_obj_t *button = Theme_actionButton(g_controls, LV_SYMBOL_HOME "   Clean the whole house", full, 60, Tone::Neutral,
                                          [] { sent(VacuumClient_clean()); });
    lv_obj_set_style_text_font(button, UI_FONT_L, 0);
    lv_obj_set_style_margin_top(button, 12, 0);
    if (v.asking)
        lv_obj_add_state(button, LV_STATE_DISABLED);
}

// "Every day 05:05  -  Kitchen, Hall"
std::string summaryOf(const VacuumAutomation &a, const std::vector<VacuumRoom> &rooms)
{
    std::string names;
    for (const VacuumRoom &room : rooms)
    {
        if (std::find(a.rooms.begin(), a.rooms.end(), room.id) != a.rooms.end())
        {
            names += (names.empty() ? "" : ", ") + room.name;
        }
    }
    std::string text = a.mode == "mop"    ? LV_SYMBOL_TINT "  "
                       : a.mode == "both" ? LV_SYMBOL_REFRESH " " LV_SYMBOL_TINT "  "
                                          : LV_SYMBOL_REFRESH "  ";
    text += VacuumModel_scheduleText(a);
    if (!names.empty())
    {
        text += "  \xE2\x80\xA2  " + names;
    }
    return text;
}

void onScheduleSwitch(lv_obj_t *toggle, VacuumAutomation a)
{
    const bool on = lv_obj_has_state(toggle, LV_STATE_CHECKED);
    if (on && a.time.empty())
    {
        // No time yet: the form asks for one.
        lv_obj_remove_state(toggle, LV_STATE_CHECKED);
        a.on = true;
        VacuumEditor_open(a);
        return;
    }
    a.on = on;
    if (on && a.days == 0)
    {
        a.days = 127;
    }
    sent(VacuumClient_saveAutomation(a));
}

void addAutomation(const VacuumView &v, const VacuumAutomation &a, int32_t full)
{
    lv_obj_t *row = Theme_row(g_controls, full, LV_SIZE_CONTENT);
    Theme_bgColor(row, UI_COL_SURFACE_ALT);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 12, 0);
    lv_obj_set_style_pad_gap(row, 12, 0);

    lv_obj_t *text = Theme_column(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_style_pad_gap(text, 6, 0);
    lv_obj_t *name = Theme_label(text, a.name.c_str(), UI_FONT_L, UI_COL_TEXT);
    lv_obj_set_width(name, lv_pct(100));
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_t *summary = Theme_label(text, summaryOf(a, v.rooms).c_str(), UI_FONT_S, UI_COL_TEXT_DIM);
    lv_obj_set_width(summary, lv_pct(100));
    lv_label_set_long_mode(summary, LV_LABEL_LONG_WRAP);

    if (!a.editable)
    {
        return; // it can be run (above) and read; there is nothing else to offer
    }
    lv_obj_t *toggle = lv_switch_create(row);
    lv_obj_set_size(toggle, 76, 42);
    if (a.on)
    {
        lv_obj_add_state(toggle, LV_STATE_CHECKED);
    }
    auto *copy = new VacuumAutomation(a);
    lv_obj_add_event_cb(
        toggle,
        [](lv_event_t *e) {
            onScheduleSwitch(lv_event_get_target_obj(e), *static_cast<VacuumAutomation *>(lv_event_get_user_data(e)));
        },
        LV_EVENT_VALUE_CHANGED, copy);
    lv_obj_add_event_cb(
        toggle, [](lv_event_t *e) { delete static_cast<VacuumAutomation *>(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, copy);

    const VacuumAutomation automation = a;
    Theme_actionButton(row, LV_SYMBOL_EDIT, 56, 52, Tone::Neutral, [automation] { VacuumEditor_open(automation); });
    Theme_actionButton(row, LV_SYMBOL_TRASH, 56, 52, Tone::Neutral, [automation] {
        const std::string id = automation.id;
        Modal_confirm("Delete automation?", "\"" + automation.name + "\" will be gone.", "Delete", Tone::Danger,
                      [id] { sent(VacuumClient_deleteAutomation(id)); });
    });
}

void addAutomations(const VacuumView &v, int32_t full)
{
    VacuumWidgets_heading(g_controls, "Automations");
    for (const VacuumAutomation &a : v.automations)
    {
        addAutomation(v, a, full);
    }
    const auto own = std::count_if(v.automations.begin(), v.automations.end(),
                                   [](const VacuumAutomation &a) { return a.editable; });
    if (!v.rooms.empty() && own < kVacuumMaxOwnAutomations)
    {
        Theme_actionButton(g_controls, LV_SYMBOL_PLUS "   New automation", full, 56, Tone::Neutral,
                           [] { VacuumEditor_open(VacuumAutomation()); });
    }
}

// What can be done depends on what the robot is doing; rebuilt only when that changes.
void buildControls(const VacuumView &v)
{
    lv_obj_clean(g_controls);
    g_start = nullptr;
    g_shownRooms = v.rooms;
    g_shownSuction = v.suction;
    g_shownWater = v.water;
    const int32_t full = lv_obj_get_content_width(g_controls) > 0 ? lv_obj_get_content_width(g_controls) : 760;
    if (v.phase == VacuumPhase::Offline || v.phase == VacuumPhase::NoData || !v.controls)
    {
        return;
    }
    const bool canStart = v.phase == VacuumPhase::Docked || v.phase == VacuumPhase::Idle;
    const bool canStop = v.phase == VacuumPhase::Cleaning;
    const bool canHome = v.phase == VacuumPhase::Cleaning || v.phase == VacuumPhase::Paused || v.phase == VacuumPhase::Idle;
    lv_obj_t *button = nullptr;
    if (canStop)
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_STOP "   Stop", full, 72, Tone::Accent, [] { sent(VacuumClient_stop()); });
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canHome)
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_HOME "   Send it home", full, 60,
                                    v.phase == VacuumPhase::Paused ? Tone::Accent : Tone::Neutral,
                                    [] { sent(VacuumClient_goHome()); });
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canStart)
    {
        addRoutines(v, full);
        if (!v.rooms.empty())
        {
            addRoomClean(v, full);
        }
        addWholeHouse(v, full);
    }
    if (v.hasAutomations)
    {
        addAutomations(v, full);
    }
}

// Everything buildControls() draws from, as one string.
std::string controlsKey(const VacuumView &v)
{
    std::string key = std::to_string(static_cast<int>(v.phase)) + (v.controls ? "c" : "-") + (v.asking ? "a" : "-") +
                      (v.hasAutomations ? "h" : "-") + (v.mopFitted ? "m" : "-") + std::to_string(v.suction) +
                      std::to_string(v.water);
    for (const std::string &s : v.scenes)
        key += "|" + s;
    for (const VacuumRoom &r : v.rooms)
        key += "|" + std::to_string(r.id) + r.name;
    for (const VacuumAutomation &a : v.automations)
        key += "|" + VacuumModel_automationJson(a) + (a.editable ? "e" : "-");
    return key;
}

void refreshSheet()
{
    if (!Modal_isOpen(g_sheet))
    {
        return;
    }
    const VacuumView v = VacuumClient_view();
    Theme_setText(g_name, v.name.c_str());
    Theme_setText(g_headline, v.headline.c_str());
    Theme_setText(g_detail, v.detail.c_str());
    Theme_textColor(g_detail, v.asking ? UI_COL_ACCENT : UI_COL_TEXT_DIM);
    Theme_setText(g_battery, batteryText(v).c_str());
    paintBar(g_bar, v.battery, g_sheetPercent, g_sheetColour);
    lv_obj_set_style_opa(g_bar, v.battery < 0 ? LV_OPA_40 : LV_OPA_COVER, 0);

    const std::string key = controlsKey(v);
    if (key != g_controlsKey)
    {
        g_controlsKey = key;
        buildControls(v);
    }
}
} // namespace

lv_obj_t *VacuumCard_create(lv_obj_t *parent, int32_t width, int32_t height)
{
    g_card = lv_obj_create(parent);
    lv_obj_remove_style_all(g_card);
    lv_obj_set_size(g_card, width, height);
    lv_obj_set_style_radius(g_card, 16, 0);
    Theme_bgColor(g_card, UI_COL_SURFACE_ALT);
    lv_obj_set_style_bg_opa(g_card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(g_card, UI_COL_SURFACE_HI, LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(g_card, 12, 0);
    lv_obj_set_style_pad_gap(g_card, 10, 0);
    lv_obj_add_flag(g_card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(g_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(g_card, onCard, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *picture = lv_image_create(g_card);
    lv_image_set_src(picture, &img_vacuum_small);
    lv_obj_remove_flag(picture, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *info = lv_obj_create(g_card);
    lv_obj_remove_style_all(info);
    lv_obj_set_height(info, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(info, 1);
    lv_obj_remove_flag(info, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(info, 6, 0);
    g_cardName = Theme_label(info, "Vacuum", UI_FONT_M, UI_COL_TEXT);
    lv_obj_set_width(g_cardName, lv_pct(100));
    lv_label_set_long_mode(g_cardName, LV_LABEL_LONG_DOT);
    g_cardState = Theme_label(info, "", UI_FONT_S, UI_COL_TEXT_DIM);
    lv_obj_set_width(g_cardState, lv_pct(100));
    lv_label_set_long_mode(g_cardState, LV_LABEL_LONG_DOT);

    lv_obj_t *batteryRow = lv_obj_create(info);
    lv_obj_remove_style_all(batteryRow);
    lv_obj_set_size(batteryRow, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(batteryRow, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(batteryRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(batteryRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(batteryRow, 8, 0);
    g_cardBar = makeBar(batteryRow, 70, 6);
    g_cardBattery = Theme_label(batteryRow, "", UI_FONT_S, UI_COL_TEXT_DIM);

    VacuumCard_refresh();
    return g_card;
}

void VacuumCard_refresh()
{
    if (g_card == nullptr)
    {
        return;
    }
    const VacuumView v = VacuumClient_view();
    Theme_setText(g_cardName, v.name.c_str());
    Theme_setText(g_cardState, shortState(v));
    Theme_textColor(g_cardState, v.asking ? UI_COL_ACCENT
                                 : (v.phase == VacuumPhase::Error || !v.problem.empty() ? UI_COL_WARN : UI_COL_TEXT_DIM));
    Theme_setText(g_cardBattery, batteryText(v).c_str());
    paintBar(g_cardBar, v.battery, g_cardPercent, g_cardColour);
    // Dimmed when there is nothing true to show, but still tappable: the sheet says why.
    const bool dim = v.phase == VacuumPhase::Unbound || v.phase == VacuumPhase::NoData || v.phase == VacuumPhase::Offline;
    const lv_opa_t opa = dim ? LV_OPA_60 : LV_OPA_COVER;
    if (lv_obj_get_style_opa(g_card, 0) != opa)
    {
        lv_obj_set_style_opa(g_card, opa, 0);
    }
}

void VacuumSheet_open()
{
    if (!VacuumClient_bound())
    {
        Bind_chooseFor(Role::Vacuum);
        return;
    }
    if (Modal_isOpen(g_sheet))
    {
        return;
    }
    ModalOptions options;
    options.title = "Robot vacuum";
    options.size = ModalSize::Sheet;
    options.onClosed = [] {
        if (g_sheetTimer)
        {
            lv_timer_delete(g_sheetTimer);
            g_sheetTimer = nullptr;
        }
        g_sheet = 0;
    };
    lv_obj_t *body = nullptr;
    g_sheet = Modal_open(options, &body);
    g_sheetPercent = -2;
    g_sheetColour = 0;
    g_controlsKey.clear();

    // Top, kept short so the buttons are on the first screen: the picture, who it is and what it is doing, its battery.
    lv_obj_t *top = Theme_row(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(top, 18, 0);
    lv_obj_t *picture = lv_image_create(top);
    lv_image_set_src(picture, &img_vacuum_small);

    lv_obj_t *about = Theme_column(top, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(about, 1);
    lv_obj_set_style_pad_gap(about, 4, 0);
    g_name = Theme_label(about, "", UI_FONT_S, UI_COL_TEXT_DIM);
    g_headline = Theme_label(about, "", UI_FONT_XL, UI_COL_TEXT);
    g_detail = Theme_label(about, "", UI_FONT_M, UI_COL_TEXT_DIM);
    lv_obj_set_width(g_detail, lv_pct(100));
    lv_label_set_long_mode(g_detail, LV_LABEL_LONG_WRAP);

    lv_obj_t *power = Theme_column(top, 120, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(power, 8, 0);
    g_battery = Theme_label(power, "", UI_FONT_L, UI_COL_TEXT);
    g_bar = makeBar(power, lv_pct(100), 10);

    g_controls = Theme_column(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(g_controls, 12, 0);
    lv_obj_set_style_pad_top(g_controls, 6, 0);
    lv_obj_update_layout(body);

    refreshSheet();
    g_sheetTimer = lv_timer_create([](lv_timer_t *) { refreshSheet(); }, 400, nullptr);
}

void VacuumUi_announce(const VacuumNews &news)
{
    switch (news.kind)
    {
    case VacuumNews::Kind::Started:
        Notify_keep(NotifySeverity::Info, news.robot + " started cleaning", news.text);
        break;
    case VacuumNews::Kind::Ended:
        if (news.text == "Finished")
        {
            Notify_keep(NotifySeverity::Ok, news.robot + " finished cleaning");
        }
        else
        {
            Notify_keep(NotifySeverity::Warn, news.robot + " stopped cleaning", news.text);
        }
        break;
    case VacuumNews::Kind::Error:
        Notify_keep(NotifySeverity::Crit, news.robot + " needs a hand", news.text);
        Alarm_show(news.robot + " needs a hand", news.text);
        break;
    }
}
