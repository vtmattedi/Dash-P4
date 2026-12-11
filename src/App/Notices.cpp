#include "Notifications.h"

#include <deque>

namespace
{
std::deque<Notice> g_notices; // newest first
size_t g_unread = 0;
} // namespace

void Notify_keep(NotifySeverity severity, const std::string &title, const std::string &body)
{
    g_notices.push_front({severity, title, body, time(nullptr)});
    if (g_notices.size() > kNoticesKept)
    {
        g_notices.pop_back();
    }
    if (g_unread < g_notices.size())
    {
        ++g_unread;
    }
    Notify(severity, std::string(), title, body);
}

size_t Notices_count() { return g_notices.size(); }
const Notice &Notices_at(size_t index) { return g_notices.at(index); }
size_t Notices_unread() { return g_unread; }
void Notices_markRead() { g_unread = 0; }

void Notices_clear()
{
    g_notices.clear();
    g_unread = 0;
}
