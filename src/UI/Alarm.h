#pragma once
#include <string>

// The full-screen red alarm: wakes the panel, pulses red a few times with the problem in large letters, and goes away
// after about three seconds or at a tap. A second one replaces the first. LVGL task only.
void Alarm_show(const std::string &title, const std::string &sentence);
