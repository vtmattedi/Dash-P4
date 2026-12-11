#include "VacuumEditor.h"

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <strings.h>

#include "App/Notifications.h"
#include "Modal.h"
#include "Theme.h"
#include "VacuumWidgets.h"

namespace
{
constexpr int kMinuteStep = 5;

ModalId g_editor = 0;
VacuumAutomation g_draft;
std::vector<std::string> g_otherNames; // running one is by name, so two may not share it
bool g_scheduled = false;
int g_hour = 9, g_minute = 0;
lv_obj_t *g_nameInput, *g_scheduleBox, *g_hourLabel, *g_minuteLabel, *g_error;

void paintTime()
{
    char text[4];
    snprintf(text, sizeof(text), "%02d", g_hour);
    Theme_setText(g_hourLabel, text);
    snprintf(text, sizeof(text), "%02d", g_minute);
    Theme_setText(g_minuteLabel, text);
}

// [-]  05  [+]
lv_obj_t *stepper(lv_obj_t *parent, int *value, int step, int wrap)
{
    Theme_actionButton(parent, LV_SYMBOL_MINUS, 60, 56, Tone::Neutral, [value, step, wrap] {
        *value = (*value / step * step - step + wrap) % wrap;
        paintTime();
    });
    lv_obj_t *label = Theme_label(parent, "", UI_FONT_XXL, UI_COL_TEXT);
    lv_obj_set_width(label, 64);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    Theme_actionButton(parent, LV_SYMBOL_PLUS, 60, 56, Tone::Neutral, [value, step, wrap] {
        *value = (*value / step * step + step) % wrap;
        paintTime();
    });
    return label;
}

void addDays(lv_obj_t *parent, int32_t width)
{
    static const char *const kName[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    lv_obj_t *row = Theme_row(parent, width, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(row, 8, 0);
    for (int i = 1; i <= 7; ++i) // Monday first
    {
        const int day = i % 7;
        lv_obj_t *button = Theme_button(row, kName[day], (width - 6 * 8) / 7, 52, Tone::Neutral);
        VacuumWidgets_paintChoice(button, g_draft.days & (1 << day));
        lv_obj_add_event_cb(
            button,
            [](lv_event_t *e) {
                const int bit = 1 << static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
                g_draft.days ^= bit;
                VacuumWidgets_paintChoice(lv_event_get_target_obj(e), g_draft.days & bit);
            },
            LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(day)));
    }
}

std::string trimmed(const std::string &s)
{
    const size_t first = s.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(' ') - first + 1);
}

void save()
{
    VacuumAutomation a = g_draft;
    a.name = trimmed(lv_textarea_get_text(g_nameInput));
    const char *wrong = nullptr;
    if (a.name.empty())
    {
        wrong = "Give it a name";
    }
    else if (std::any_of(g_otherNames.begin(), g_otherNames.end(),
                         [&](const std::string &other) { return strcasecmp(other.c_str(), a.name.c_str()) == 0; }))
    {
        wrong = "Pick a different name";
    }
    else if (a.rooms.empty())
    {
        wrong = "Pick at least one room";
    }
    else if (a.suction <= 0 && a.water <= 0)
    {
        wrong = "Pick suction or water";
    }
    else if (g_scheduled && a.days == 0)
    {
        wrong = "Pick at least one day";
    }
    if (wrong)
    {
        Theme_setText(g_error, wrong);
        lv_obj_scroll_to_view(g_error, LV_ANIM_ON);
        return;
    }
    a.mode = VacuumWidgets_mode(a.suction, a.water);
    a.on = g_scheduled;
    if (g_scheduled || !a.time.empty()) // switching a schedule off keeps its time for next time
    {
        char text[16];
        snprintf(text, sizeof(text), "%02d:%02d", g_hour, g_minute);
        a.time = text;
    }
    if (!VacuumClient_saveAutomation(a))
    {
        Theme_setText(g_error, "Not sent. Try again in a moment.");
        return;
    }
    Notify(NotifySeverity::Ok, "vacuum", "Saving", a.name);
    Modal_close(g_editor);
}
} // namespace

void VacuumEditor_open(const VacuumAutomation &automation)
{
    if (Modal_isOpen(g_editor))
    {
        return;
    }
    const VacuumView v = VacuumClient_view();
    g_draft = automation;
    g_otherNames.clear();
    for (const VacuumAutomation &other : v.automations)
    {
        if (other.id != automation.id)
        {
            g_otherNames.push_back(other.name);
        }
    }
    const bool isNew = automation.id.empty();
    if (isNew)
    {
        g_draft.suction = v.suction ? v.suction : 2;
        g_draft.water = 0;
    }
    else
    {
        // The saved mode says which of the two is off; a level it never stored starts in the middle.
        g_draft.suction = g_draft.mode == "mop" ? 0 : (g_draft.suction ? g_draft.suction : 2);
        g_draft.water = g_draft.mode == "vacuum" ? 0 : (g_draft.water ? g_draft.water : 2);
    }
    g_scheduled = automation.on;
    g_hour = 9;
    g_minute = 0;
    if (automation.time.size() == 5)
    {
        g_hour = atoi(automation.time.substr(0, 2).c_str());
        g_minute = atoi(automation.time.substr(3).c_str());
    }

    ModalOptions options;
    options.title = isNew ? "New automation" : "Change automation";
    options.size = ModalSize::Sheet;
    options.onClosed = [] { g_editor = 0; };
    lv_obj_t *body = nullptr, *footer = nullptr;
    g_editor = Modal_open(options, &body, &footer);
    lv_obj_update_layout(body);
    const int32_t full = lv_obj_get_content_width(body) > 0 ? lv_obj_get_content_width(body) : 760;

    VacuumWidgets_heading(body, "Name");
    g_nameInput = lv_textarea_create(body);
    lv_obj_set_width(g_nameInput, full);
    lv_textarea_set_one_line(g_nameInput, true);
    lv_textarea_set_max_length(g_nameInput, 32);
    lv_textarea_set_text(g_nameInput, g_draft.name.c_str());
    lv_textarea_set_placeholder_text(g_nameInput, "Morning clean");
    lv_obj_set_style_text_font(g_nameInput, UI_FONT_L, 0);
    Keyboard_attach(g_nameInput);

    VacuumWidgets_heading(body, "Rooms");
    VacuumWidgets_rooms(body, full, v.rooms, &g_draft.rooms, nullptr);

    VacuumWidgets_heading(body, "How");
    VacuumWidgets_suction(body, full, &g_draft.suction, nullptr);
    // An automation that already mops keeps the choice even while the mop is off the robot.
    if (v.mopFitted || g_draft.water > 0)
    {
        VacuumWidgets_water(body, full, &g_draft.water, nullptr);
    }

    lv_obj_t *head = Theme_row(body, full, 56);
    lv_obj_t *title = VacuumWidgets_heading(head, "Run on a schedule");
    lv_obj_set_flex_grow(title, 1);
    lv_obj_t *toggle = lv_switch_create(head);
    lv_obj_set_size(toggle, 80, 44);
    if (g_scheduled)
    {
        lv_obj_add_state(toggle, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(
        toggle,
        [](lv_event_t *e) {
            g_scheduled = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
            VacuumWidgets_show(g_scheduleBox, g_scheduled);
        },
        LV_EVENT_VALUE_CHANGED, nullptr);

    g_scheduleBox = Theme_column(body, full, LV_SIZE_CONTENT);
    lv_obj_t *time = Theme_row(g_scheduleBox, full, 60);
    lv_obj_set_flex_align(time, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    g_hourLabel = stepper(time, &g_hour, 1, 24);
    Theme_label(time, ":", UI_FONT_XXL, UI_COL_TEXT);
    g_minuteLabel = stepper(time, &g_minute, kMinuteStep, 60);
    paintTime();
    addDays(g_scheduleBox, full);
    VacuumWidgets_show(g_scheduleBox, g_scheduled);

    g_error = Theme_label(body, "", UI_FONT_M, UI_COL_DANGER);

    Theme_actionButton(footer, "Cancel", 150, 52, Tone::Neutral, [] { Modal_close(g_editor); });
    Theme_actionButton(footer, "Save", 200, 52, Tone::Accent, save);
}
