// Power task: the only owner of the relays.
// Every 10 ms: read the INA226, feed the power manager, apply its relay decisions.
// Every 100 ms: heater control + safety rules -> requests to the power manager.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "app.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace app {

static const char* TAG = "power";
static core::PowerManager s_pm;

// Turn channel n off and raise an alarm. Lock held by the caller.
static void trip(int n, const char* what, const char* detail) {
    ChannelLive& c = g_live.ch[n];
    c.mode = Mode::Off;
    c.want = false;
    char t[22], l2[22];
    std::snprintf(t, sizeof t, "ALARM  TC%d", n);
    std::snprintf(l2, sizeof l2, "Heater K%d is OFF", n + 1);
    post_alarm(n, t, detail ? detail : what, l2);  // recursive lock
}

// Heater control and per-channel safety. Lock held by the caller.
// Service mode: heaters switched by hand. The power manager still sequences and budgets
// them; safety still applies: over max temperature, runaway (with a valid reading),
// and an on-time limit, because a ceramic heater without its probe burns out.
static void service_control(uint32_t now) {
    const Settings& cfg = g_cfg;
    for (int n = 0; n < kN; ++n) {
        const ChannelCfg& cc = cfg.ch[n];
        ChannelLive& c = g_live.ch[n];
        if (c.service_on) {
            const char* why = nullptr;
            if (g_live.stop)
                why = "STOP";
            else if (c.valid && c.temp_c > cc.max_c)
                why = "Over max temperature";
            else if (now - c.service_on_ms >= cfg.service_max_on_s * 1000)
                why = "Service time limit";
            else if (c.relay_on && c.valid && !std::isnan(c.on_ref_c) &&
                     now - c.on_ref_ms >= cfg.runaway_s * 1000 &&
                     c.temp_c - c.on_ref_c < cfg.runaway_rise_c && c.temp_c < cc.max_c - 20)
                why = "Heating, no rise";
            if (why) {
                c.service_on = false;
                char t[22], l2[22];
                std::snprintf(t, sizeof t, "SERVICE  K%d", n + 1);
                std::snprintf(l2, sizeof l2, "Heater K%d is OFF", n + 1);
                if (std::strcmp(why, "STOP")) post_alarm(n, t, why, l2);
            }
        }
        if (c.relay_on && c.valid && !std::isnan(c.on_ref_c) && now - c.on_ref_ms >= cfg.runaway_s * 1000) {
            c.on_ref_ms = now;
            c.on_ref_c = c.temp_c;
        }
        c.want = c.service_on;
        s_pm.request(n, c.want, 0.0f);
    }
}

static void control(uint32_t now) {
    const Settings& cfg = g_cfg;
    if (g_live.service) {
        service_control(now);
        return;
    }
    for (int n = 0; n < kN; ++n) {
        const ChannelCfg& cc = cfg.ch[n];
        ChannelLive& c = g_live.ch[n];
        const bool stale = !c.valid || now - c.t_ms > cfg.stale_ms;
        const bool active = cc.enabled && c.mode != Mode::Off && !g_live.stop;
        bool desired = false;

        if (active) {
            if (c.fault || c.no_drdy || c.cj_missing) {
                trip(n, "Thermocouple fault",
                     c.cj_missing ? "Cold junction missing"
                     : c.no_drdy  ? "Converter no answer"
                                  : core::max31856::fault_text(c.fault));
            } else if (stale) {
                trip(n, "No reading", "Reading stale");
            } else if (c.temp_c > cc.max_c) {
                trip(n, "Over limit", "Over max temperature");
            } else if (c.relay_on && !std::isnan(c.on_ref_c) &&
                       now - c.on_ref_ms >= cfg.runaway_s * 1000 &&
                       c.temp_c - c.on_ref_c < cfg.runaway_rise_c &&
                       c.temp_c < cc.setpoint_c - 2 * cc.hyst_c) {
                // Heating for runaway_s without the probe seeing a rise: the probe is
                // probably not on the heater. A ceramic heater in free air burns out.
                trip(n, "No temperature rise", "Heating, no rise");
            } else if (c.misses) {
                desired = false;  // the last reading failed: off until one succeeds (no trip yet)
            } else if (c.mode == Mode::Auto) {
                // On/off with hysteresis and a minimum switching time (relay wear).
                const bool d = c.want ? (c.temp_c < cc.setpoint_c)
                                      : (c.temp_c < cc.setpoint_c - cc.hyst_c);
                desired = c.want;
                if (d != c.want && now - c.last_switch_ms >= cfg.min_switch_ms) desired = d;
            } else if (c.mode == Mode::Manual) {
                const uint32_t w = cfg.window_ms ? cfg.window_ms : 20000;
                const uint32_t phase = (now + n * (w / kN)) % w;  // staggered windows
                desired = phase < w / 100 * cc.manual_pct;
            }
        }
        // Runaway reference moves on every runaway_s while the rise is fine.
        if (c.relay_on && !std::isnan(c.on_ref_c) && now - c.on_ref_ms >= cfg.runaway_s * 1000) {
            c.on_ref_ms = now;
            c.on_ref_c = c.temp_c;
        }
        // Bring-up relay test: allowed only with the channel Off and below its limit.
        if (!active && !g_live.stop && now < c.pulse_until_ms &&
            !(c.valid && c.temp_c > cc.max_c))
            desired = true;

        if (c.mode == Mode::Off || !active) {
            if (desired != c.want) c.last_switch_ms = now;
            c.want = desired;
        } else if (desired != c.want) {
            c.want = desired;
            c.last_switch_ms = now;
        }
        const float prio = std::isnan(c.temp_c) ? 0.0f : cc.setpoint_c - c.temp_c;
        s_pm.request(n, c.want, prio);
    }
}

static void task(void*) {
    esp_task_wdt_add(nullptr);
    {
        Guard g;
        s_pm.set_config(g_cfg.power);
        for (int k = 0; k < kN; ++k) s_pm.set_learned(k, g_cfg.learned_cold_w[k], g_cfg.learned_hot_w[k]);
        g_ina.set_gain(g_cfg.ina_gain);
    }
    TickType_t wake = xTaskGetTickCount();
    uint32_t iter = 0;
    bool was_stop = false;
    while (true) {
        esp_task_wdt_reset();
        const uint32_t now = now_ms();

        float amps = 0, volts = 0;
        const bool ok = g_live.ina_ok && g_ina.read(&amps, &volts) == ESP_OK;
        // Heater power: current through the shunt times the voltage after it.
        if (ok) s_pm.on_sample(now, amps * volts, volts);

        {
            Guard g;
            s_pm.set_config(g_cfg.power);
            g_ina.set_gain(g_cfg.ina_gain);
            if (g_live.learned_reset) {
                for (int k = 0; k < kN; ++k) s_pm.set_learned(k, 0, 0);
                g_live.learned_reset = false;
            }
            if (g_live.stop && !was_stop) s_pm.all_off(now);
            was_stop = g_live.stop;
            if (iter % 10 == 0) control(now);
        }
        s_pm.step(now);
        for (int k = 0; k < kN; ++k) hw::relays::set(k, s_pm.relay_on(k));

        int who = -1;
        core::PowerAlarm a;
        while ((a = s_pm.take_alarm(&who)) != core::PowerAlarm::None) {
            char l1[22] = "", l2[22] = "";
            switch (a) {
                case core::PowerAlarm::Overload:
                    std::snprintf(l1, sizeof l1, "Overload %.0f W", s_pm.last_power_w());
                    std::snprintf(l2, sizeof l2, "K%d turned off", who + 1);
                    break;
                case core::PowerAlarm::SupplySag:
                    std::snprintf(l1, sizeof l1, "Supply sag %.1f V", s_pm.last_bus_v());
                    std::snprintf(l2, sizeof l2, "K%d turned off", who + 1);
                    break;
                case core::PowerAlarm::NoReading:
                    std::snprintf(l1, sizeof l1, "No power reading");
                    std::snprintf(l2, sizeof l2, "All heaters OFF");
                    break;
                case core::PowerAlarm::OverRelay:
                    std::snprintf(l1, sizeof l1, "K%d peak %.0f W", who + 1, s_pm.cold_w(who));
                    std::snprintf(l2, sizeof l2, "over relay 10 A");
                    break;
                case core::PowerAlarm::NeverFits:
                    std::snprintf(l1, sizeof l1, "K%d needs %.0f W", who + 1, s_pm.start_cost_w(who));
                    std::snprintf(l2, sizeof l2, "more than budget");
                    break;
                default:
                    break;
            }
            post_alarm(who, "POWER", l1, l2);
        }

        {
            Guard g;
            g_live.power_w = ok ? amps * volts : 0;
            g_live.amps = amps;
            g_live.bus_v = volts;
            for (int k = 0; k < kN; ++k) {
                ChannelLive& c = g_live.ch[k];
                const bool on = s_pm.relay_on(k);
                if (on && !c.relay_on) {  // runaway reference at turn-on
                    c.on_ref_ms = now;
                    c.on_ref_c = c.temp_c;
                }
                c.relay_on = on;
                c.queue_pos = s_pm.queue_position(k);
                c.power_w = on ? (s_pm.hot_w(k) > 0 ? s_pm.hot_w(k) : s_pm.cold_w(k)) : 0;
                c.duty_avg += ((on ? 1.0f : 0.0f) - c.duty_avg) * (0.010f / 60.0f);
                g_live.cold_w[k] = s_pm.cold_w(k);
                g_live.hot_w[k] = s_pm.hot_w(k);
                if (g_live.learned_reset) continue;  // reset_learned() pending
                if (std::fabs(g_cfg.learned_cold_w[k] - s_pm.cold_w(k)) > 1.0f ||
                    std::fabs(g_cfg.learned_hot_w[k] - s_pm.hot_w(k)) > 1.0f) {
                    g_cfg.learned_cold_w[k] = s_pm.cold_w(k);
                    g_cfg.learned_hot_w[k] = s_pm.hot_w(k);
                    g_live.learned_dirty = true;
                }
            }
        }
        ++iter;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
    }
}

void start_power_task() {
    // Highest application priority, core 1 (Wi-Fi, later, runs on core 0).
    xTaskCreatePinnedToCore(task, "power", 4096, nullptr, 10, nullptr, 1);
    ESP_LOGI(TAG, "started");
}

}  // namespace app
