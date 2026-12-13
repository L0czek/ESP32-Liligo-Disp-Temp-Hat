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
    e.wifi_on = wifi_on();
    std::snprintf(e.wifi_pass, sizeof e.wifi_pass, "%s", wifi_pass());
    e.ssid = wifi_ssid();
    e.clients = wifi_clients();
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
        if (e.wifi_on != wifi_on()) wifi_set_on(e.wifi_on);
        if (std::strcmp(e.wifi_pass, wifi_pass())) wifi_set_pass(e.wifi_pass);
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
