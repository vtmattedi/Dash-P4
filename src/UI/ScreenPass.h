#pragma once

/// Panel self-healing cycle for faint edge/column ghosts (image sticking): full-screen solid colours (red, green, blue,
/// white, black) changing every 2 s on the system layer, above everything. It keeps the panel awake (no rest view, no
/// dimming) and ends on the first touch, on ScreenPass_stop(), or after `minutes` when that is above 0. With 0 minutes it
/// runs until touched. LVGL task only, or with the LVGL lock held.
void ScreenPass_start(int minutes);
void ScreenPass_stop();
bool ScreenPass_active();
