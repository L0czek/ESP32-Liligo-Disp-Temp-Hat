// Application state shared between the tasks. One mutex guards g_cfg and g_live;
// hold it only for copies, never across I/O.
#pragma once

#include <cmath>
#include <cstdint>

#include "board.h"
#include "hw.h"
#include "power_manager.h"
#include "screens.h"
#include "thermo.h"

namespace app {

using gfx::Mode;
constexpr int kN = board::kChannels;
constexpr int kOwMax = 12;  // DS18B20s on the bus: U7 + U8 + a probe per channel, + spare

// ------------------------------------------------------------------ settings (NVS)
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

// ------------------------------------------------------------------ live state
struct ChannelLive {
    // measurement
    float temp_c = NAN;
    float cj_c = NAN;       // CJ used: the MAX31856's CJ register (written, or measured)
    core::CjSource cj_src = core::CjSource::Board;
    bool cj_missing = false;   // the configured reference has no reading: not measured
    uint8_t fault = 0;      // MAX31856 SR
    bool no_drdy = false;
    uint32_t t_ms = 0;      // time of the last good reading
    bool valid = false;
    // control
    Mode mode = Mode::Off;  // always Off after boot
    bool want = false;      // controller request
    uint32_t last_switch_ms = 0;
    uint32_t pulse_until_ms = 0;  // bring-up relay test
    uint32_t on_ref_ms = 0;       // runaway detection reference
    float on_ref_c = NAN;
    float duty_avg = 0;           // 0..1, display
    // power manager view
    bool relay_on = false;
    int queue_pos = 0;
    float power_w = 0;
    // alarm
    bool alarm_unacked = false;
    // service mode
    bool service_on = false;      // switched on by hand
    uint32_t service_on_ms = 0;
};

struct OwSensor {
    uint64_t rom = 0;
    float c = NAN;
    bool ok = false;
    uint32_t t_ms = 0;  // time of the reading in c
};

struct Live {
    ChannelLive ch[kN];
    float power_w = 0, bus_v = 0, amps = 0;
    bool ina_ok = false;
    bool tc_ok = false;
    bool display_ok = false;
    bool pcf_ok = false;
    bool stop = false;
    bool service = false;  // service mode: heaters switched by hand, automatic control off
    OwSensor ow[kOwMax];
    int ow_count = 0;
    float cj_top = NAN, cj_bottom = NAN;
    float cold_w[kN] = {}, hot_w[kN] = {};
    bool learned_dirty = false;
    int alarms_unacked = 0;
};

// Worst problem with a channel's last measurement, or nullptr.
inline const char* channel_fault(const ChannelLive& c) {
    if (c.cj_missing) return "NO CJ";
    if (c.no_drdy) return "NO ADC";
    return core::max31856::fault_text(c.fault);
}

extern Settings g_cfg;
extern Live g_live;

void lock();
void unlock();
struct Guard {
    Guard() { lock(); }
    ~Guard() { unlock(); }
};

uint32_t now_ms();

// hardware
extern hw::I2cBus g_i2c;
extern hw::Pcf8574 g_pcf;
extern hw::Max31856 g_max;
extern hw::Ina226 g_ina;
extern hw::Sh1106 g_oled;
extern hw::Encoder g_enc;

// settings.cpp
void settings_load();
void settings_save();  // takes the lock itself

// alarms (alarms.cpp): messages for the panel and the console log
struct Alarm {
    char title[22];
    char line1[22];
    char line2[22];
    int channel;  // -1 = global
};
void post_alarm(int channel, const char* title, const char* line1, const char* line2);
bool next_alarm(Alarm* a);  // UI: pop the oldest pending popup

// commands (callable from UI and console; take the lock themselves)
void request_stop();
void request_resume();
bool set_mode(int n, Mode m);  // false if refused (disabled channel, stopped)
void ack_alarm(int n);
void enter_service();             // all channels to OFF, automatic control suspended
void exit_service();              // all hand-switched heaters off, back to normal
bool service_toggle(int n);
// All heaters (one object): common setpoint for every channel; mode for every enabled one.
void set_all_setpoint(float c);   // clamped per channel to its max; saves settings
int set_all_mode(Mode m);         // returns how many channels took the mode       // false if refused (STOP active, over max temperature)

// web.cpp: Wi-Fi access point + web interface
void start_web();
const char* wifi_ssid();
const char* wifi_pass();
bool wifi_on();
int wifi_clients();
bool wifi_set_pass(const char* p);  // 8..63 characters; applies after reboot
void wifi_set_on(bool on);           // applies after reboot

// tasks
void start_power_task();
void start_measure_tasks();
void start_ui_task();
void start_console();

}  // namespace app
