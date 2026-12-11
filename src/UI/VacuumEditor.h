#pragma once
#include "App/VacuumClient.h"

// The form for one automation: name, rooms, mode, level and schedule. LVGL task only.

/// Open it for `automation`; one with an empty id creates a new automation.
void VacuumEditor_open(const VacuumAutomation &automation);
