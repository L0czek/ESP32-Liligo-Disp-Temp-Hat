#include "settings_access.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "app.h"

namespace app {

static void fill_env(core::Env& e, core::SensorSeen* seen) {
    e.cfg = &g_cfg;
    // During STOP every relay is forced off: nothing heats, and the panel offers the menu
    // there precisely so settings can be changed (resume restarts the modes as they were).
    for (int n = 0; n < kN; ++n)
        e.heating[n] = !g_live.stop && (g_live.ch[n].mode != Mode::Off || g_live.ch[n].service_on);
    for (int i = 0; i < g_live.ow_count; ++i)
        seen[i] = {g_live.ow[i].rom, g_live.ow[i].ok ? g_live.ow[i].c : NAN};
    e.sensors = seen;
    e.nsensors = g_live.ow_count;
    WifiCfg w;
    wifi_settings(&w);
    e.wifi_on = w.on;
    e.wifi_client = w.client;
    std::snprintf(e.wifi_pass, sizeof e.wifi_pass, "%s", w.pass);
    std::snprintf(e.home_ssid, sizeof e.home_ssid, "%s", w.home);
    std::snprintf(e.home_pass, sizeof e.home_pass, "%s", w.home_pass);
    std::snprintf(e.hostname, sizeof e.hostname, "%s", w.host);
    e.ssid = wifi_ssid();
    e.clients = wifi_clients();
    e.address = wifi_address();
}

void read_settings(const std::function<void(const core::Env&)>& f) {
    core::SensorSeen seen[kOwMax];
    core::Env e;
    Guard g;
    fill_env(e, seen);
    f(e);
}

core::Result change_setting(const std::function<core::Result(core::Env&)>& f) {
    core::SensorSeen seen[kOwMax];
    core::Env e;
    core::Result r;
    {
        Guard g;
        fill_env(e, seen);
        r = f(e);
        // A channel no longer fitted must not resume heating after STOP.
        for (int n = 0; n < kN; ++n)
            if (!g_cfg.ch[n].enabled && g_live.ch[n].mode != Mode::Off) {
                g_live.ch[n].mode = Mode::Off;
                g_live.ch[n].want = false;
            }
    }
    if (!r.ok) return r;
    if (r.cfg_changed) settings_save();
    if (r.wifi_changed) {
        WifiCfg w;
        w.on = e.wifi_on;
        w.client = e.wifi_client;
        std::snprintf(w.pass, sizeof w.pass, "%s", e.wifi_pass);
        std::snprintf(w.home, sizeof w.home, "%s", e.home_ssid);
        std::snprintf(w.home_pass, sizeof w.home_pass, "%s", e.home_pass);
        std::snprintf(w.host, sizeof w.host, "%s", e.hostname);
        wifi_store(w);
    }
    return r;
}

void reset_learned() {
    {
        Guard g;
        g_live.learned_reset = true;  // the power task clears its copy; until then it
        for (int k = 0; k < kN; ++k)  // does not copy learned values back into g_cfg
            g_cfg.learned_cold_w[k] = g_cfg.learned_hot_w[k] = 0;
    }
    settings_save();
}

bool calibrate_current(float meter_a, char* msg, size_t n) {
    float gain;
    {
        Guard g;
        gain = core::calibrated_gain(g_cfg.ina_gain, g_live.amps, meter_a);
        if (std::isnan(gain)) {
            std::snprintf(msg, n, "%s", meter_a > 0 ? "need at least 0.5 A flowing" : "meter reading must be > 0");
            return false;
        }
        g_cfg.ina_gain = gain;
    }
    settings_save();
    std::snprintf(msg, n, "gain %.4f", gain);
    return true;
}

}  // namespace app
