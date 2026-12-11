#pragma once
#include "lvgl.h"

// The notifications kept by Notify_keep() (App/Notifications.h): a bell, and the list it opens. LVGL task only.

/// A tappable bell inside `parent`, `height` tall. Hidden until there is something to show.
lv_obj_t *NoticeBell_create(lv_obj_t *parent, int32_t height);
/// Show it, and colour it while something is unread. Cheap; call from a refresh timer.
void NoticeBell_refresh(lv_obj_t *bell);
/// Open the list. Opening it marks everything read.
void NotificationList_open();
