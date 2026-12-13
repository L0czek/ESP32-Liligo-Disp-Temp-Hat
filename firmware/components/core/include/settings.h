// Settings kept in NVS as one blob (main/state.cpp). The layout is the NVS format:
// changing it needs a kSettingsVersion bump, which resets every setting.
#pragma once

#include <cstdint>

#include "board.h"
#include "power_manager.h"
#include "thermo.h"

namespace core {

constexpr int kN = board::kChannels;

struct ChannelCfg {
    bool enabled = false;      // no probe/heater fitted -> leave disabled
    uint8_t tc_type = 3;       // core::max31856::TcType, 3 = K
    float setpoint_c = 100.0f;
    float max_c = 350.0f;      // hard limit: alarm + heater off
    float hyst_c = 2.0f;       // on/off control band below the setpoint
    uint8_t manual_pct = 0;    // duty in Manual mode
    uint64_t cj_ref = core::kCjBoard;  // cold-junction reference: board, internal or a ROM
};

struct Settings {
    uint32_t version = 0;
    ChannelCfg ch[kN];
    uint64_t cj_top_rom = 0;     // DS18B20 U7 (top of the terminal row); 0 = unassigned
    uint64_t cj_bottom_rom = 0;  // DS18B20 U8 (bottom)
    float ina_gain = 1.0f;       // shunt gain correction (two-terminal TME shunt: calibrate)
    core::PowerConfig power;
    float learned_cold_w[kN] = {};
    float learned_hot_w[kN] = {};
    uint32_t window_ms = 20000;      // Manual-mode time-proportioning window
    uint32_t min_switch_ms = 5000;   // relay minimum on/off time in Auto mode
    uint32_t runaway_s = 60;         // on this long with < runaway_rise_c rise -> alarm
    float runaway_rise_c = 5.0f;
    uint32_t stale_ms = 5000;        // reading older than this -> heater off
    bool rotate = false;
    uint8_t contrast = 0x80;
    uint32_t sleep_s = 600;          // display off after this; 0 = never
    uint32_t service_max_on_s = 120; // service mode: a heater switched on by hand turns off after this
};

}  // namespace core
