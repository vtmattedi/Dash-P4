#pragma once
#include "lvgl.h"

// The robot vacuum (App/VacuumClient.h) on screen, in two sizes:
//
//   the card    in the quick-actions drawer: the robot's picture, its name, what it is doing in a few words and its
//               battery. A tap opens the sheet (or, with no vacuum chosen yet, the device picker).
//   the sheet   a dialog with the bigger picture, the state in plain words, the battery, and only the buttons that make
//               sense right now: Clean the whole house and the saved routines while it rests, Stop and Send it home
//               while it cleans, Send it home while paused. Nothing to press while it is offline, busy on its own, or
//               when its bridge has the controls turned off; the sheet says which.
//
// LVGL task only.

/// Build the card inside `parent` (a flex row), `width` x `height`. Once.
lv_obj_t *VacuumCard_create(lv_obj_t *parent, int32_t width, int32_t height);
/// Repaint the card from the current state. Cheap; call from the drawer's refresh timer.
void VacuumCard_refresh();
/// Open the sheet (or the device picker when no vacuum is bound).
void VacuumSheet_open();
