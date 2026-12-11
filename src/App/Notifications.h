#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <string>

// Two things. Notify() is one line of feedback ("Reboot sent", "No transport is connected") in the status bar for a few
// seconds, and nothing more. Notify_keep() is for things that happened while nobody may have been looking (the robot
// finished, or got stuck): it also goes into a short list, opened from the bell in the status bar and on the resting
// screen (UI/NotificationList). The list lives in memory only. LVGL task only.

enum class NotifySeverity : uint8_t
{
    Info,
    Ok,
    Warn,
    Crit
};

/// Show `title` (and `body` after a dash) in the status bar. `source` is not used; call sites keep passing it so they read
/// the same as before.
void Notify(NotifySeverity severity, const std::string &source, const std::string &title,
            const std::string &body = std::string());

struct Notice
{
    NotifySeverity severity;
    std::string title;
    std::string body;
    time_t at; // wall clock; not meaningful before SNTP has set it
};

constexpr size_t kNoticesKept = 30;

/// Notify(), and remember it in the list.
void Notify_keep(NotifySeverity severity, const std::string &title, const std::string &body = std::string());

size_t Notices_count();
/// Newest first.
const Notice &Notices_at(size_t index);
size_t Notices_unread();
void Notices_markRead();
void Notices_clear();
