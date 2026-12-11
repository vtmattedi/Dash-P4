#include "Alarm.h"

#include "Rest.h"
#include "Theme.h"

namespace
{
// Solid colour swaps, not a fade: blending the whole screen every frame is far too slow on this panel (see Modal.cpp).
constexpr uint32_t kStepMs = 375;
constexpr int kSteps = 8; // four pulses, three seconds

lv_obj_t *g_alarm = nullptr;
lv_timer_t *g_timer = nullptr;
int g_step = 0;

void dismiss()
{
    if (g_timer)
    {
        lv_timer_delete(g_timer);
        g_timer = nullptr;
    }
    if (g_alarm)
    {
        lv_obj_delete_async(g_alarm); // may be called from its own click event
        g_alarm = nullptr;
    }
}

void onStep(lv_timer_t *)
{
    if (++g_step >= kSteps)
    {
        dismiss();
        return;
    }
    lv_obj_set_style_bg_color(g_alarm, lv_color_hex(g_step % 2 ? 0x5C0A12 : 0xD71D2F), 0);
}
} // namespace

void Alarm_show(const std::string &title, const std::string &sentence)
{
    dismiss();
    Rest_wake();
    lv_display_trigger_activity(nullptr);

    g_alarm = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_alarm);
    lv_obj_set_size(g_alarm, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(g_alarm, lv_color_hex(0xD71D2F), 0);
    lv_obj_set_style_bg_opa(g_alarm, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_alarm, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_alarm, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(g_alarm, 48, 0);
    lv_obj_set_style_pad_gap(g_alarm, 28, 0);
    lv_obj_set_flex_flow(g_alarm, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_alarm, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(g_alarm, [](lv_event_t *) { dismiss(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_move_foreground(g_alarm);

    const lv_color_t white = lv_color_white();
    Theme_label(g_alarm, LV_SYMBOL_WARNING, &font_ui_48, white);
    lv_obj_t *heading = Theme_label(g_alarm, title.c_str(), UI_FONT_XL, white);
    lv_obj_set_width(heading, lv_pct(100));
    lv_obj_set_style_text_align(heading, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *text = Theme_label(g_alarm, sentence.c_str(), &font_ui_48, white);
    lv_obj_set_width(text, lv_pct(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);

    g_step = 0;
    g_timer = lv_timer_create(onStep, kStepMs, nullptr);
}
