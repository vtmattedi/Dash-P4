#pragma once
#include "lvgl.h"

#include "App/VacuumClient.h"

// The robot vacuum (App/VacuumClient.h) on screen:
//
//   the card    in the quick-actions drawer: the robot's picture, its name, what it is doing in a few words and its
//               battery. A tap opens the sheet (or, with no vacuum chosen yet, the device picker).
//   the sheet   how it is doing, then only what can be done now. At rest: one tap on an automation (or the whole house),
//               or pick rooms, a mode and a level and press Start; below that the automations, to switch, change,
//               create and delete. While it works: Stop and Send it home. Nothing is explained away: a control that
//               does not apply is not there.
//
// LVGL task only.

/// Build the card inside `parent` (a flex row), `width` x `height`. Once.
lv_obj_t *VacuumCard_create(lv_obj_t *parent, int32_t width, int32_t height);
/// Repaint the card from the current state. Cheap; call from the drawer's refresh timer.
void VacuumCard_refresh();
/// Open the sheet (or the device picker when no vacuum is bound).
void VacuumSheet_open();
/// Tell the room: a notification for a start, an end or an error, and the red alarm for an error.
void VacuumUi_announce(const VacuumNews &news);
