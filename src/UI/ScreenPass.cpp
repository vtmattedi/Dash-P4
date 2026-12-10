#include "UI/ScreenPass.h"

#include "UI/Rest.h"
#include "lvgl.h"

namespace
{
constexpr uint32_t kStepMs = 2000;
constexpr uint32_t kColours[] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF, 0x000000};

lv_obj_t *g_cover = nullptr;
lv_timer_t *g_timer = nullptr;
int g_step = 0;
int g_remaining = 0; // ticks of kStepMs left; 0 or less with g_untilTouched means no limit
bool g_untilTouched = false;

void onTick(lv_timer_t *)
{
    if (!g_cover)
    {
        return;
    }
    lv_obj_set_style_bg_color(g_cover, lv_color_hex(kColours[g_step++ % 5]), 0);
    // The cycle is the point: keep the rest view and the dimmer away from it.
    lv_display_trigger_activity(nullptr);
    if (!g_untilTouched && --g_remaining <= 0)
    {
        ScreenPass_stop();
    }
}

void onTouch(lv_event_t *)
{
    // Deleting from inside its own event: let LVGL do it after the handler returns.
    if (g_timer)
    {
        lv_timer_delete(g_timer);
        g_timer = nullptr;
    }
    if (g_cover)
    {
        lv_obj_delete_async(g_cover);
        g_cover = nullptr;
    }
}
} // namespace

void ScreenPass_stop()
{
    if (g_timer)
    {
        lv_timer_delete(g_timer);
        g_timer = nullptr;
    }
    if (g_cover)
    {
        lv_obj_delete(g_cover);
        g_cover = nullptr;
    }
}

bool ScreenPass_active() { return g_cover != nullptr; }

void ScreenPass_start(int minutes)
{
    ScreenPass_stop();
    if (Rest_active())
    {
        Rest_wake(); // heal on the full-brightness screen, not under the rest view
    }
    g_untilTouched = minutes <= 0;
    g_remaining = minutes * 30; // 30 ticks of 2 s a minute
    g_step = 0;

    g_cover = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(g_cover);
    lv_obj_set_size(g_cover, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(g_cover, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_cover, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cover, onTouch, LV_EVENT_CLICKED, nullptr);

    g_timer = lv_timer_create(onTick, kStepMs, nullptr);
    lv_timer_ready(g_timer); // first colour straight away
}
