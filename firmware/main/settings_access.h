// The settings table (core/setting_table.h) against the live firmware: builds the Env
// under the state lock, and stores what changed after releasing it (NVS is I/O).
#pragma once

#include <cstddef>
#include <functional>

#include "setting_table.h"

namespace app {

// Runs f with the lock held and an Env describing the firmware now.
void read_settings(const std::function<void(const core::Env&)>& f);
// Same, for a change; afterwards saves the settings blob or the Wi-Fi keys if they changed.
core::Result change_setting(const std::function<core::Result(core::Env&)>& f);

void reset_learned();  // the power task forgets every heater's learned powers
// Corrects the current gain so the present reading matches a meter's; false + msg if not.
bool calibrate_current(float meter_a, char* msg, size_t n);

}  // namespace app
