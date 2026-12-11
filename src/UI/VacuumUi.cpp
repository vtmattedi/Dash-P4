#include "VacuumUi.h"

#include <algorithm>
#include <stdio.h>
#include <string>
#include <vector>

#include "App/Notifications.h"
#include "App/VacuumClient.h"
#include "Assets/Icons.h"
#include "Bind.h"
#include "Drawer.h"
#include "Modal.h"
#include "Theme.h"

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

void addHeading(lv_obj_t *parent, const char *title, const char *subtitle)
{
    lv_obj_t *t = Theme_label(parent, title, UI_FONT_L, UI_COL_TEXT);
    lv_obj_set_style_pad_top(t, 6, 0);
    if (subtitle)
    {
        lv_obj_t *s = Theme_label(parent, subtitle, UI_FONT_S, UI_COL_TEXT_DIM);
        lv_obj_set_width(s, lv_pct(100));
        lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
    }
}

void addNote(lv_obj_t *parent, const char *text)
{
    lv_obj_t *n = Theme_label(parent, text, UI_FONT_S, UI_COL_TEXT_FAINT);
    lv_obj_set_width(n, lv_pct(100));
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
}

void sent(bool ok)
{
    if (!ok)
    {
        notifyNotSent();
    }
}

// --- Choosing rooms ------------------------------------------------------------------------------------------------

constexpr const char *kModes[] = {"vacuum", "mop", "both"};
constexpr const char *kModeNames[] = {"Vacuum", "Mop", "Vacuum and mop"};

ModalId g_picker = 0;
std::vector<VacuumRoom> g_pickRooms;
std::vector<bool> g_picked;
std::vector<lv_obj_t *> g_roomButtons;
lv_obj_t *g_modeButtons[3];
lv_obj_t *g_start;
int g_mode = 0;

void paintChoice(lv_obj_t *button, bool chosen)
{
    lv_obj_set_style_bg_color(button, chosen ? UI_COL_ACCENT : UI_COL_SURFACE_HI, 0);
}

void paintPicker()
{
    size_t count = 0;
    for (size_t i = 0; i < g_roomButtons.size(); ++i)
    {
        paintChoice(g_roomButtons[i], g_picked[i]);
        count += g_picked[i] ? 1 : 0;
    }
    for (int m = 0; m < 3; ++m)
    {
        paintChoice(g_modeButtons[m], m == g_mode);
    }
    std::string text = "Pick a room";
    if (count > 0)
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

void openRoomPicker()
{
    g_pickRooms = VacuumClient_view().rooms;
    if (g_pickRooms.empty() || Modal_isOpen(g_picker))
    {
        return;
    }
    g_picked.assign(g_pickRooms.size(), false);
    g_roomButtons.clear();
    g_mode = 0;

    ModalOptions options;
    options.title = "Which rooms?";
    options.size = ModalSize::Wide;
    options.onClosed = [] { g_picker = 0; };
    lv_obj_t *body = nullptr;
    g_picker = Modal_open(options, &body);
    lv_obj_update_layout(body);
    const int32_t full = lv_obj_get_content_width(body) > 0 ? lv_obj_get_content_width(body) : 500;

    lv_obj_t *grid = Theme_row(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, 10, 0);
    for (size_t i = 0; i < g_pickRooms.size(); ++i)
    {
        g_roomButtons.push_back(Theme_actionButton(grid, g_pickRooms[i].name.c_str(), (full - 20) / 3, 56, Tone::Neutral, [i] {
            g_picked[i] = !g_picked[i];
            paintPicker();
        }));
    }

    addHeading(body, "How?", nullptr);
    lv_obj_t *modes = Theme_row(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(modes, 10, 0);
    for (int m = 0; m < 3; ++m)
    {
        g_modeButtons[m] = Theme_actionButton(modes, kModeNames[m], (full - 20) / 3, 56, Tone::Neutral, [m] {
            g_mode = m;
            paintPicker();
        });
    }

    g_start = Theme_actionButton(body, "Pick a room", full, 64, Tone::Accent, [] {
        std::vector<int> ids;
        for (size_t i = 0; i < g_pickRooms.size(); ++i)
        {
            if (g_picked[i])
            {
                ids.push_back(g_pickRooms[i].id);
            }
        }
        if (!ids.empty())
        {
            sent(VacuumClient_cleanRooms(ids, kModes[g_mode]));
            Modal_close(g_picker);
        }
    });
    paintPicker();
}

// The buttons depend on what the robot is doing; rebuilt only when that changes.
void buildControls(const VacuumView &v)
{
    lv_obj_clean(g_controls);
    const int32_t full = lv_obj_get_content_width(g_controls) > 0 ? lv_obj_get_content_width(g_controls) : 500;
    if (v.phase == VacuumPhase::Offline || v.phase == VacuumPhase::NoData)
    {
        addNote(g_controls, "The panel shows it again as soon as it is back.");
        return;
    }
    if (!v.controls)
    {
        addNote(g_controls, "Its bridge has the controls turned off, so this panel can only watch it.");
        return;
    }
    const bool canStart = v.phase == VacuumPhase::Docked || v.phase == VacuumPhase::Idle;
    const bool canStop = v.phase == VacuumPhase::Cleaning;
    const bool canHome = v.phase == VacuumPhase::Cleaning || v.phase == VacuumPhase::Paused || v.phase == VacuumPhase::Idle;
    lv_obj_t *button = nullptr;
    if (canStart)
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_PLAY "   Clean the whole house", full, 64, Tone::Accent,
                                    [] { sent(VacuumClient_clean()); });
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canStop)
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_STOP "   Stop", full, 64, Tone::Accent, [] { sent(VacuumClient_stop()); });
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canHome)
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_HOME "   Send it home", full, 56,
                                    v.phase == VacuumPhase::Paused ? Tone::Accent : Tone::Neutral,
                                    [] { sent(VacuumClient_goHome()); });
        lv_obj_set_style_text_font(button, UI_FONT_M, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canStart && !v.rooms.empty())
    {
        button = Theme_actionButton(g_controls, LV_SYMBOL_LIST "   Choose rooms...", full, 64, Tone::Neutral,
                                    [] { openRoomPicker(); });
        lv_obj_set_style_text_font(button, UI_FONT_L, 0);
        if (v.asking)
            lv_obj_add_state(button, LV_STATE_DISABLED);
    }
    if (canStart && !v.scenes.empty())
    {
        addHeading(g_controls, "Saved routines", "From the Xiaomi app. Some of them mop.");
        for (const std::string &scene : v.scenes)
        {
            const std::string text = scene;
            lv_obj_t *row = Theme_actionButton(g_controls, (LV_SYMBOL_RIGHT "   " + text).c_str(), full, 52, Tone::Neutral,
                                               [text] { sent(VacuumClient_clean(text)); });
            lv_obj_t *label = lv_obj_get_child(row, 0);
            lv_obj_set_style_text_font(label, UI_FONT_M, 0);
            lv_obj_align(label, LV_ALIGN_LEFT_MID, 16, 0);
            if (v.asking)
                lv_obj_add_state(row, LV_STATE_DISABLED);
        }
    }
    if (v.phase == VacuumPhase::Paused)
    {
        addNote(g_controls, "It can't pick up the clean from here. Send it home, then start again when it is back.");
    }
    else if (v.phase == VacuumPhase::Returning)
    {
        addNote(g_controls, "Nothing to do: it is on its way back to the dock.");
    }
    else if (v.phase == VacuumPhase::Busy || v.phase == VacuumPhase::Error || v.phase == VacuumPhase::Unknown)
    {
        addNote(g_controls, "Controls come back once it is resting, cleaning or paused.");
    }
    addNote(g_controls, "Room names, schedules, suction and water are still set in the Xiaomi Home app.");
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

    std::string key = std::to_string(static_cast<int>(v.phase)) + (v.controls ? "c" : "-") + (v.asking ? "a" : "-");
    for (const std::string &s : v.scenes)
        key += "|" + s;
    for (const VacuumRoom &r : v.rooms)
        key += "|" + std::to_string(r.id) + r.name;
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
    options.size = ModalSize::Wide;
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

    // Top: the picture, and beside it who it is, what it is doing and its battery.
    lv_obj_t *top = Theme_row(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(top, 24, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *picture = lv_image_create(top);
    lv_image_set_src(picture, &img_vacuum_large);

    lv_obj_t *about = Theme_column(top, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(about, 1);
    lv_obj_set_style_pad_gap(about, 8, 0);
    g_name = Theme_label(about, "", UI_FONT_XL, UI_COL_TEXT);
    g_headline = Theme_label(about, "", UI_FONT_L, UI_COL_TEXT);
    g_detail = Theme_label(about, "", UI_FONT_M, UI_COL_TEXT_DIM);
    lv_obj_set_width(g_detail, lv_pct(100));
    lv_label_set_long_mode(g_detail, LV_LABEL_LONG_WRAP);
    lv_obj_t *batteryRow = Theme_row(about, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(batteryRow, 8, 0);
    Theme_label(batteryRow, "Battery", UI_FONT_S, UI_COL_TEXT_DIM);
    lv_obj_t *spacer = lv_obj_create(batteryRow);
    Theme_plain(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);
    g_battery = Theme_label(batteryRow, "", UI_FONT_M, UI_COL_TEXT);
    g_bar = makeBar(about, lv_pct(100), 10);

    g_controls = Theme_column(body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(g_controls, 12, 0);
    lv_obj_set_style_pad_top(g_controls, 12, 0);
    lv_obj_update_layout(body);

    refreshSheet();
    g_sheetTimer = lv_timer_create([](lv_timer_t *) { refreshSheet(); }, 400, nullptr);
}
