// Application state shared between the tasks. One mutex guards g_cfg and g_live;
// hold it only for copies, never across I/O.
#pragma once

#include <cmath>
#include <cstdint>

#include "alarm_list.h"
#include "board.h"
#include "hw.h"
#include "power_manager.h"
#include "screens.h"
#include "settings.h"
#include "thermo.h"

namespace app {

using gfx::Mode;
constexpr int kN = board::kChannels;
constexpr int kOwMax = 12;  // DS18B20s on the bus: U7 + U8 + a probe per channel, + spare

// ------------------------------------------------------------------ settings (NVS)
using core::ChannelCfg;
using core::Settings;

// ------------------------------------------------------------------ live state
struct ChannelLive {
    // measurement
    float temp_c = NAN;
    float cj_c = NAN;       // CJ used: the MAX31856's CJ register (written, or measured)
    core::CjSource cj_src = core::CjSource::Board;
    bool cj_missing = false;   // the configured reference has no reading: not measured
    uint8_t fault = 0;      // MAX31856 SR
    bool no_drdy = false;
    uint8_t misses = 0;     // failed readings in a row, not yet reported (measure_task)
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
    // service mode
    bool service_on = false;      // switched on by hand
    uint32_t service_on_ms = 0;
};

struct OwSensor {
    uint64_t rom = 0;
    float c = NAN;
    bool ok = false;
    uint32_t t_ms = 0;  // time of the reading in c
    uint32_t fails = 0;  // failed reads since boot (CRC, no answer): diagnostics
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
    bool learned_reset = false;  // request: power task forgets the learned powers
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
// Unacknowledged alarms (core::AlarmList, the only record): the panel shows the oldest as a
// popup until acknowledged; the web page and the console list them. Each takes the lock.
using Alarm = core::AlarmEntry;
void post_alarm(int channel, const char* title, const char* line1, const char* line2);
bool oldest_alarm(Alarm* a);          // the panel's popup
int alarm_list(Alarm* out, int max);  // newest first
int alarm_count();
bool channel_alarm(int n);            // an unacknowledged alarm about channel n
bool ack_alarm(uint32_t id);
void ack_all_alarms();

// commands (callable from UI and console; take the lock themselves)
void request_stop();
void request_resume();
bool set_mode(int n, Mode m);  // false if refused (disabled channel, stopped)
void enter_service();             // all channels to OFF, automatic control suspended
void exit_service();              // all hand-switched heaters off, back to normal
bool service_toggle(int n);
// All heaters (one object): common setpoint for every channel; mode for every enabled one.
void set_all_setpoint(float c);   // clamped per channel to its max; saves settings
int set_all_mode(Mode m);         // returns how many channels took the mode       // false if refused (STOP active, over max temperature)

// web.cpp: Wi-Fi (own access point, or client of the home network) + web interface
struct WifiCfg {          // stored in NVS "wifi"; applies after a reboot
    bool on = true;
    bool client = false;  // false: own access point
    char pass[65] = "";   // the access point's password
    char home[33] = "";   // client mode: the home network
    char home_pass[65] = "";
    char host[33] = "hat";  // <host>.local, and the name the router lists
};
void start_web();
const char* wifi_ssid();       // the access point's name
int wifi_clients();            // stations on the access point
const char* wifi_address();    // IP address, or why there is none; read under Guard
bool wifi_linked();            // a client on our AP, or joined the home network
void wifi_settings(WifiCfg* out);
void wifi_store(const WifiCfg& c);  // NVS, then the RAM copy under Guard

// tasks
void start_power_task();
void start_measure_tasks();
void start_ui_task();
void start_console();

}  // namespace app
