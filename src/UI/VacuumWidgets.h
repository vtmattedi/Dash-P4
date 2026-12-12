#pragma once
#include <functional>
#include <string>
#include <vector>

#include "App/VacuumModel.h"
#include "Theme.h"

// The choosers the vacuum sheet and the automation editor share. Each reads and writes the caller's value through the
// pointer, which must outlive the widgets. LVGL task only.

/// Highlight a chosen button.
void VacuumWidgets_paintChoice(lv_obj_t *button, bool chosen);

/// A small heading line.
lv_obj_t *VacuumWidgets_heading(lv_obj_t *parent, const char *text);

/// One toggle chip per room, three across. `selected` holds room ids; ids without a chip are left alone.
void VacuumWidgets_rooms(lv_obj_t *parent, int32_t width, const std::vector<VacuumRoom> &rooms, std::vector<int> *selected,
                         std::function<void()> changed);

/// Suction: Off (when there is a mop to use instead), then 1..4 rising bars. Returns the box (heading and buttons).
lv_obj_t *VacuumWidgets_suction(lv_obj_t *parent, int32_t width, int *level, std::function<void()> changed,
                                bool canBeOff = true);
/// Water: Off, then 1..3 drops.
lv_obj_t *VacuumWidgets_water(lv_obj_t *parent, int32_t width, int *level, std::function<void()> changed);
/// The robot's mode word for the two levels: suction only vacuums, water only mops, both do both.
const char *VacuumWidgets_mode(int suction, int water);

void VacuumWidgets_show(lv_obj_t *obj, bool shown);
