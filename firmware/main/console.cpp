// Serial console (115200 baud through the T-U2T): bring-up and settings until the
// panel menu exists. Type "help" for the list.
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "esp_console.h"
#include "esp_log.h"

namespace app {

static const char* TAG = "console";

static const char* mode_name(Mode m) {
    return m == Mode::Auto ? "AUTO" : m == Mode::Manual ? "MAN" : "OFF";
}

// "24.1b": value and source (b = U7/U8, p = probe, i = MAX31856 internal); "---" = the
// reference has no reading (NO CJ); "-" = not measured (channel off).
static const char* cj_text(const ChannelLive& c, char* buf, size_t len) {
    const char src = c.cj_src == core::CjSource::Probe      ? 'p'
                     : c.cj_src == core::CjSource::Internal ? 'i'
                                                            : 'b';
    if (c.cj_missing)
        std::snprintf(buf, len, "  ---%c", src);
    else if (std::isnan(c.cj_c))
        std::snprintf(buf, len, "     -");
    else
        std::snprintf(buf, len, "%5.1f%c", c.cj_c, src);
    return buf;
}

// ------------------------------------------------------------------ status
static int cmd_status(int, char**) {
    Guard g;
    std::printf("power %.1f W  (%.2f A, %.2f V)  budget %.0f W  INA226 %s  STOP %s\n",
                g_live.power_w, g_live.amps, g_live.bus_v, g_cfg.power.budget_w(),
                g_live.ina_ok ? "ok" : "MISSING", g_live.stop ? "YES" : "no");
    std::printf("chips: expander %s  INA226 %s  MAX31856 %s  display %s\n",
                g_live.pcf_ok ? "ok" : "MISSING", g_live.ina_ok ? "ok" : "MISSING",
                g_live.tc_ok ? "ok" : "no answer", g_live.display_ok ? "ok" : "MISSING");
    std::printf("CJ top %.2f  bottom %.2f  (1-Wire sensors: %d)\n", g_live.cj_top,
                g_live.cj_bottom, g_live.ow_count);
    std::printf("ch en type   temp     cj  set  max mode relay queue fault\n");
    char cjb[12];
    for (int n = 0; n < kN; ++n) {
        const ChannelLive& c = g_live.ch[n];
        const ChannelCfg& cc = g_cfg.ch[n];
        const char* f = channel_fault(c);
        std::printf("%d  %s  %c  %7.2f %6s %4.0f %4.0f %-4s K%d:%s %5d %s%s\n", n,
                    cc.enabled ? "y" : "-", "BEJKNRST"[cc.tc_type & 7],
                    c.valid ? c.temp_c : NAN, cj_text(c, cjb, sizeof cjb), cc.setpoint_c, cc.max_c, mode_name(c.mode),
                    n + 1, c.relay_on ? "ON " : "off", c.queue_pos, f ? f : "",
                    c.alarm_unacked ? " [alarm]" : "");
    }
    std::printf("cj: b = U7/U8, p = probe, i = MAX31856 internal; --- = no reading (NO CJ)\n");
    return 0;
}

static int cmd_i2cscan(int, char**) {
    for (int a = 0x08; a < 0x78; ++a)
        if (g_i2c.probe(static_cast<uint8_t>(a))) std::printf("found 0x%02x\n", a);
    std::printf("expected: 0x38 PCF8574A or 0x20 PCF8574, 0x3c SH1106, 0x40 INA226\n");
    return 0;
}

// ------------------------------------------------------------------ channels
static int cmd_ch(int argc, char** argv) {
    if (argc < 3) {
        std::printf("ch <0-7> on|off|auto|man|stop|set <C>|max <C>|hyst <C>|pct <0-100>|type <B|E|J|K|N|R|S|T>\n"
                    "         |cj board|internal|<index from 'ow'>\n"
                    "  on/off = channel fitted (enabled) or not; auto/man/stop = heating mode\n"
                    "  cj = cold-junction reference: board = U7/U8 along the row, internal =\n"
                    "       MAX31856 sensor, index = that DS18B20 probe (J12). If it has no\n"
                    "       reading the channel reports NO CJ and does not heat.\n");
        return 1;
    }
    const int n = std::atoi(argv[1]);
    if (n < 0 || n >= kN) return 1;
    const char* what = argv[2];
    const float v = argc > 3 ? std::strtof(argv[3], nullptr) : NAN;
    bool save = true;
    if (!std::strcmp(what, "auto") || !std::strcmp(what, "man")) {
        if (!set_mode(n, what[0] == 'a' ? Mode::Auto : Mode::Manual)) {
            std::printf("refused: channel disabled or STOP active\n");
            return 1;
        }
        save = false;
    } else if (!std::strcmp(what, "stop")) {
        set_mode(n, Mode::Off);
        save = false;
    } else {
        Guard g;
        ChannelCfg& c = g_cfg.ch[n];
        if (!std::strcmp(what, "on"))
            c.enabled = true;
        else if (!std::strcmp(what, "off")) {
            c.enabled = false;
            g_live.ch[n].mode = Mode::Off;
        } else if (!std::strcmp(what, "set") && !std::isnan(v))
            c.setpoint_c = std::fmin(v, c.max_c);
        else if (!std::strcmp(what, "max") && !std::isnan(v))
            c.max_c = v;
        else if (!std::strcmp(what, "hyst") && !std::isnan(v))
            c.hyst_c = v;
        else if (!std::strcmp(what, "pct") && !std::isnan(v))
            c.manual_pct = static_cast<uint8_t>(std::fmax(0, std::fmin(100, v)));
        else if (!std::strcmp(what, "type") && argc > 3) {
            const char* p = std::strchr("BEJKNRST", argv[3][0]);
            if (!p || !argv[3][0]) return 1;
            c.tc_type = static_cast<uint8_t>(p - "BEJKNRST");
        } else if (!std::strcmp(what, "cj") && argc > 3) {
            if (!std::strcmp(argv[3], "board")) {
                c.cj_ref = core::kCjBoard;
            } else if (!std::strcmp(argv[3], "internal")) {
                c.cj_ref = core::kCjInternal;
            } else {
                const int i = std::atoi(argv[3]);
                if (i < 0 || i >= g_live.ow_count || !std::isdigit(argv[3][0])) return 1;
                const uint64_t rom = g_live.ow[i].rom;
                if (rom == g_cfg.cj_top_rom || rom == g_cfg.cj_bottom_rom) {
                    std::printf("that is U7/U8; use 'cj board' for the on-board sensors\n");
                    return 1;
                }
                c.cj_ref = rom;
            }
        } else
            return 1;
    }
    if (save) settings_save();
    return 0;
}

static int cmd_all(int argc, char** argv) {
    if (argc >= 3 && !std::strcmp(argv[1], "set")) {
        set_all_setpoint(std::strtof(argv[2], nullptr));
    } else if (argc >= 2 && !std::strcmp(argv[1], "auto")) {
        std::printf("%d channel(s) in AUTO\n", set_all_mode(Mode::Auto));
    } else if (argc >= 2 && !std::strcmp(argv[1], "stop")) {
        set_all_mode(Mode::Off);
    } else {
        std::printf("all set <C> | all auto | all stop   (every channel / every enabled channel)\n");
        return 1;
    }
    return 0;
}

static int cmd_wifi(int argc, char** argv) {
    if (argc >= 2 && !std::strcmp(argv[1], "on")) {
        wifi_set_on(true);
        std::printf("Wi-Fi on after reboot\n");
    } else if (argc >= 2 && !std::strcmp(argv[1], "off")) {
        wifi_set_on(false);
        std::printf("Wi-Fi off after reboot\n");
    } else if (argc >= 3 && !std::strcmp(argv[1], "pass")) {
        if (!wifi_set_pass(argv[2])) {
            std::printf("password must be 8..63 characters\n");
            return 1;
        }
        std::printf("new password after reboot\n");
    }
    std::printf("Wi-Fi %s  SSID %s  password %s  clients %d  -> http://192.168.4.1/\n",
                wifi_on() ? "on" : "off", wifi_ssid(), wifi_pass(), wifi_clients());
    return 0;
}

static int cmd_relay(int argc, char** argv) {
    if (argc < 3 || std::strcmp(argv[2], "pulse")) {
        std::printf("relay <1-8> pulse [ms<=2000]  (channel must be OFF; goes through the power manager)\n");
        return 1;
    }
    const int k = std::atoi(argv[1]) - 1;
    if (k < 0 || k >= kN) return 1;
    int ms = argc > 3 ? std::atoi(argv[3]) : 1000;
    if (ms < 50) ms = 50;
    if (ms > 2000) ms = 2000;
    Guard g;
    g_live.ch[k].pulse_until_ms = now_ms() + ms;
    std::printf("K%d pulse %d ms (TC%d)\n", k + 1, ms, k);
    return 0;
}

static int cmd_stop(int, char**) {
    request_stop();
    return 0;
}

static int cmd_resume(int, char**) {
    request_resume();
    return 0;
}

// ------------------------------------------------------------------ sensors
static int cmd_ow(int, char**) {
    Guard g;
    for (int i = 0; i < g_live.ow_count; ++i) {
        const OwSensor& s = g_live.ow[i];
        const char* role = s.rom == g_cfg.cj_top_rom      ? " (CJ top, U7)"
                           : s.rom == g_cfg.cj_bottom_rom ? " (CJ bottom, U8)"
                                                          : "";
        std::printf("%d  %016llx  %7.3f C%s", i, static_cast<unsigned long long>(s.rom), s.c, role);
        bool first = true;
        for (int n = 0; n < kN; ++n) {
            if (g_cfg.ch[n].cj_ref != s.rom) continue;
            std::printf(first ? " (CJ probe for ch %d" : ",%d", n);
            first = false;
        }
        std::printf(first ? "\n" : ")\n");
    }
    if (!g_live.ow_count) std::printf("no DS18B20 found\n");
    return 0;
}

static int cmd_cj(int argc, char** argv) {
    if (argc < 3) {
        std::printf("cj top|bottom <index from 'ow'>   cj clear\n"
                    "  U7/U8 are under the hat, next to J2/J9: warm one and watch 'ow' to tell them apart\n");
        if (argc == 2 && !std::strcmp(argv[1], "clear")) {
            Guard g;
            g_cfg.cj_top_rom = g_cfg.cj_bottom_rom = 0;
            settings_save();
        }
        return 1;
    }
    const int i = std::atoi(argv[2]);
    {
        Guard g;
        if (i < 0 || i >= g_live.ow_count) return 1;
        for (int n = 0; n < kN; ++n) {
            if (g_cfg.ch[n].cj_ref != g_live.ow[i].rom) continue;
            std::printf("that sensor is channel %d's cold-junction probe ('ch %d cj ...')\n", n, n);
            return 1;
        }
        if (!std::strcmp(argv[1], "top"))
            g_cfg.cj_top_rom = g_live.ow[i].rom;
        else if (!std::strcmp(argv[1], "bottom"))
            g_cfg.cj_bottom_rom = g_live.ow[i].rom;
        else
            return 1;
    }
    settings_save();
    return 0;
}

static int cmd_power(int argc, char** argv) {
    if (argc >= 3) {
        const float v = std::strtof(argv[2], nullptr);
        {
            Guard g;
            core::PowerConfig& p = g_cfg.power;
            if (!std::strcmp(argv[1], "supply")) p.supply_w = v;
            else if (!std::strcmp(argv[1], "fraction")) p.usable_fraction = v;
            else if (!std::strcmp(argv[1], "reserve")) p.reserve_w = v;
            else if (!std::strcmp(argv[1], "heater")) p.nominal_hot_w = v;
            else if (!std::strcmp(argv[1], "surge")) p.surge_factor = v;
            else if (!std::strcmp(argv[1], "interval")) p.start_interval_ms = static_cast<uint32_t>(v * 1000);
            else if (!std::strcmp(argv[1], "gain")) g_cfg.ina_gain = v;
            else return 1;
        }
        settings_save();
    }
    Guard g;
    const core::PowerConfig& p = g_cfg.power;
    std::printf("supply %.0f W x %.2f - reserve %.0f W = budget %.0f W\n", p.supply_w,
                p.usable_fraction, p.reserve_w, p.budget_w());
    std::printf("heater rating %.0f W, surge x%.1f, start interval %.1f s, INA gain %.4f\n",
                p.nominal_hot_w, p.surge_factor, p.start_interval_ms / 1000.0, g_cfg.ina_gain);
    for (int k = 0; k < kN; ++k)
        std::printf("K%d  cold %5.1f W  hot %5.1f W  %s%s\n", k + 1, g_live.cold_w[k], g_live.hot_w[k],
                    g_live.ch[k].relay_on ? "ON" : "off",
                    g_live.ch[k].queue_pos ? "  waiting" : "");
    std::printf("set: power supply|fraction|reserve|heater|surge|interval|gain <value>\n");
    return 0;
}

static int cmd_ack(int, char**) {
    for (int n = 0; n < kN; ++n) ack_alarm(n);
    Guard g;
    g_live.alarms_unacked = 0;
    return 0;
}

// ------------------------------------------------------------------ registration
static void reg(const char* name, const char* help, esp_console_cmd_func_t f) {
    esp_console_cmd_t c = {};
    c.command = name;
    c.help = help;
    c.func = f;
    esp_console_cmd_register(&c);
}

void start_console() {
    esp_console_repl_t* repl = nullptr;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "hat> ";
    rc.max_cmdline_length = 128;
    esp_console_dev_uart_config_t uc = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    if (esp_console_new_repl_uart(&uc, &rc, &repl) != ESP_OK) {
        ESP_LOGE(TAG, "console init failed");
        return;
    }
    esp_console_register_help_command();
    reg("status", "Channels, power, faults", cmd_status);
    reg("i2cscan", "Scan the I2C bus", cmd_i2cscan);
    reg("ch", "Channel settings: ch <n> on|off|auto|man|stop|set|max|hyst|pct|type", cmd_ch);
    reg("all", "All heaters: all set <C> | all auto | all stop", cmd_all);
    reg("wifi", "Access point: wifi | wifi on|off | wifi pass <new>", cmd_wifi);
    reg("relay", "Relay click test: relay <1-8> pulse [ms]", cmd_relay);
    reg("stop", "All heaters off (latched)", cmd_stop);
    reg("resume", "Release STOP", cmd_resume);
    reg("ow", "List 1-Wire DS18B20 sensors", cmd_ow);
    reg("cj", "Assign cold-junction sensors: cj top|bottom <index>", cmd_cj);
    reg("power", "Power budget and learned heater powers; power <key> <value>", cmd_power);
    reg("ack", "Acknowledge all alarms", cmd_ack);
    esp_console_start_repl(repl);
}

}  // namespace app
