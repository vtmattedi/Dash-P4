#include "NotificationList.h"

#include <stdio.h>
#include <string>
#include <time.h>

#include "App/Notifications.h"
#include "Modal.h"
#include "Theme.h"

namespace
{
ModalId g_list = 0;

lv_color_t colourOf(NotifySeverity severity)
{
    return severity == NotifySeverity::Crit   ? UI_COL_DANGER
           : severity == NotifySeverity::Warn ? UI_COL_WARN
           : severity == NotifySeverity::Ok   ? UI_COL_OK
                                              : UI_COL_INFO;
}

// "14:05" today, "Tue 14:05" otherwise, empty while the clock is not set.
std::string whenText(time_t at)
{
    if (at < 1700000000)
    {
        return std::string();
    }
    const time_t now = time(nullptr);
    struct tm then, today;
    localtime_r(&at, &then);
    localtime_r(&now, &today);
    char text[16];
    strftime(text, sizeof(text), then.tm_yday == today.tm_yday ? "%H:%M" : "%a %H:%M", &then);
    return text;
}
} // namespace

lv_obj_t *NoticeBell_create(lv_obj_t *parent, int32_t height)
{
    lv_obj_t *bell = lv_obj_create(parent);
    Theme_plain(bell);
    lv_obj_set_size(bell, 48, height);
    lv_obj_add_flag(bell, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(bell, 8);
    lv_obj_add_event_cb(bell, [](lv_event_t *) { NotificationList_open(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *icon = Theme_label(bell, LV_SYMBOL_BELL, UI_FONT_L, UI_COL_TEXT_DIM);
    lv_obj_center(icon);
    lv_obj_add_flag(bell, LV_OBJ_FLAG_HIDDEN);
    return bell;
}

void NoticeBell_refresh(lv_obj_t *bell)
{
    if (!bell)
    {
        return;
    }
    if (Notices_count() == 0)
    {
        lv_obj_add_flag(bell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(bell, LV_OBJ_FLAG_HIDDEN);
    Theme_textColor(lv_obj_get_child(bell, 0), Notices_unread() > 0 ? UI_COL_ACCENT : UI_COL_TEXT_DIM);
}

void NotificationList_open()
{
    if (Modal_isOpen(g_list))
    {
        return;
    }
    ModalOptions options;
    options.title = "Notifications";
    options.size = ModalSize::Sheet;
    options.onClosed = [] { g_list = 0; };
    lv_obj_t *body = nullptr, *footer = nullptr;
    g_list = Modal_open(options, &body, &footer);

    for (size_t i = 0; i < Notices_count(); ++i)
    {
        const Notice &n = Notices_at(i);
        lv_obj_t *row = Theme_row(body, lv_pct(100), LV_SIZE_CONTENT);
        Theme_bgColor(row, UI_COL_SURFACE_ALT);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 14, 0);
        lv_obj_set_style_pad_gap(row, 14, 0);
        Theme_dot(row, 12, colourOf(n.severity));
        lv_obj_t *text = Theme_column(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(text, 1);
        lv_obj_set_style_pad_gap(text, 4, 0);
        lv_obj_t *title = Theme_label(text, n.title.c_str(), UI_FONT_L, UI_COL_TEXT);
        lv_obj_set_width(title, lv_pct(100));
        lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);
        if (!n.body.empty())
        {
            lv_obj_t *detail = Theme_label(text, n.body.c_str(), UI_FONT_M, UI_COL_TEXT_DIM);
            lv_obj_set_width(detail, lv_pct(100));
            lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
        }
        Theme_label(row, whenText(n.at).c_str(), UI_FONT_S, UI_COL_TEXT_FAINT);
    }
    if (Notices_count() == 0)
    {
        Theme_label(body, "Nothing new.", UI_FONT_M, UI_COL_TEXT_DIM);
    }
    Theme_actionButton(footer, "Clear all", 150, 52, Tone::Neutral, [] {
        Notices_clear();
        Modal_close(g_list);
    });
    Notices_markRead();
}
