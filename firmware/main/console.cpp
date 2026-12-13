// Serial console (115200 baud): status, bring-up tools and every setting through the
// settings table ("settings", "get", "set"), the same table the panel menu and the web
// page use. Type "help" for the list.
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "app.h"
#include "settings_access.h"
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
                    channel_alarm(n) ? " [alarm]" : "");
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
        std::printf("ch <0-7> auto|man|stop   heating mode (settings: 'settings ch<n>')\n");
        return 1;
    }
    const int n = std::atoi(argv[1]);
    if (n < 0 || n >= kN || !std::isdigit(static_cast<unsigned char>(argv[1][0]))) return 1;
    const char* what = argv[2];
    if (!std::strcmp(what, "auto") || !std::strcmp(what, "man")) {
        if (!set_mode(n, what[0] == 'a' ? Mode::Auto : Mode::Manual)) {
            std::printf("refused: channel not fitted, STOP or service mode\n");
            return 1;
        }
    } else if (!std::strcmp(what, "stop")) {
        set_mode(n, Mode::Off);
    } else {
        return 1;
    }
    return 0;
}

// ------------------------------------------------------------------ settings
// Settings are formatted under the lock into a buffer and printed after it: the UART
// is slow (a full list is ~0.5 s at 115200) and the power task must not wait on it.
static void describe(core::Ref r, const core::Env& e, bool detail, char* buf, size_t n) {
    char key[32], val[72], grp[24];
    core::key_of(r, key, sizeof key);
    core::format(r, e, val, sizeof val);
    core::group_of(r, grp, sizeof grp);
    const core::Info in = core::info(r);
    size_t len = std::snprintf(buf, n, "%-18s = %-10s %s%s%s\n", key, val, in.label,
                               in.kind == core::Kind::Info ? " (read-only)" : "",
                               in.reboot ? " (after reboot)" : "");
    auto add = [&](const char* fmt, auto... a) {
        if (len < n) len += std::snprintf(buf + len, n - len, fmt, a...);
    };
    if (!detail) return;
    if (in.help) add("  %s\n", in.help);
    add("  group %s\n", grp);
    if (in.kind == core::Kind::Number) add("  range %g..%g %s, step %g\n", in.min, in.max, in.unit, in.step);
    if (in.kind == core::Kind::Text) add("  %g to %g characters\n", in.min, in.max);
    if (in.kind == core::Kind::Choice || in.kind == core::Kind::Toggle) {
        add("  choices:");
        char c[40];
        for (int i = 0; i < core::choice_count(r, e); ++i) {
            core::choice_text(r, e, i, c, sizeof c);
            add(" [%s]", c);
        }
        add("\n");
    }
}

static int cmd_settings(int argc, char** argv) {
    const char* prefix = argc > 1 ? argv[1] : "";
    const size_t pl = std::strlen(prefix);
    int shown = 0;
    for (int i = 0; i < core::ref_count(); ++i) {
        const core::Ref r = core::ref_at(i);
        char key[32], grp[24];
        core::key_of(r, key, sizeof key);
        core::group_of(r, grp, sizeof grp);
        if (pl && strncasecmp(key, prefix, pl) && strncasecmp(grp, prefix, pl)) continue;
        char line[160];
        read_settings([&](const core::Env& e) { describe(r, e, false, line, sizeof line); });
        std::fputs(line, stdout);
        ++shown;
    }
    if (!shown) std::printf("no setting matches '%s'\n", prefix);
    return shown ? 0 : 1;
}

static int cmd_get(int argc, char** argv) {
    core::Ref r;
    if (argc < 2 || !core::find(argv[1], &r)) {
        std::printf("get <key>   (list them with 'settings')\n");
        return 1;
    }
    static char text[1024];  // the console runs one command at a time
    read_settings([&](const core::Env& e) { describe(r, e, true, text, sizeof text); });
    std::fputs(text, stdout);
    return 0;
}

static int cmd_set(int argc, char** argv) {
    core::Ref r;
    if (argc < 3 || !core::find(argv[1], &r)) {
        std::printf("set <key> <value>   (list them with 'settings', details with 'get <key>')\n");
        return 1;
    }
    char val[96] = "";
    for (int i = 2; i < argc; ++i) {  // a value with spaces arrives as several arguments
        if (i > 2) std::strncat(val, " ", sizeof val - std::strlen(val) - 1);
        std::strncat(val, argv[i], sizeof val - std::strlen(val) - 1);
    }
    const core::Result res = change_setting([&](core::Env& e) { return core::set_text(r, e, val); });
    if (!res.ok) {
        std::printf("refused: %s\n", res.msg);
        return 1;
    }
    std::printf(res.reboot ? "ok (after reboot)\n" : "ok\n");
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

static int cmd_wifi(int, char**) {
    WifiCfg w;
    wifi_settings(&w);
    char addr[24];
    {
        Guard g;
        std::snprintf(addr, sizeof addr, "%s", wifi_address());
    }
    if (w.client)
        std::printf("Wi-Fi %s  client of \"%s\"  IP %s  -> http://%s.local/\n", w.on ? "on" : "off",
                    w.home, addr, w.host);
    else
        std::printf("Wi-Fi %s  access point %s  password %s  clients %d  -> http://192.168.4.1/ or http://%s.local/\n",
                    w.on ? "on" : "off", wifi_ssid(), w.pass, wifi_clients(), w.host);
    std::printf("change with 'settings wifi' / 'set wifi.<key> ...' (after reboot)\n");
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
        char id[12];
        core::sensor_id(s.rom, id, sizeof id);
        std::printf("%d  %s  %016llx  %7.3f C  fails %u%s", i, id, static_cast<unsigned long long>(s.rom), s.c,
                    static_cast<unsigned>(s.fails), role);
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

static int cmd_power(int argc, char** argv) {
    if (argc >= 2 && !std::strcmp(argv[1], "reset")) {
        reset_learned();
        std::printf("learned heater powers cleared\n");
    } else if (argc >= 3 && !std::strcmp(argv[1], "calibrate")) {
        char msg[48];
        const bool ok = calibrate_current(std::strtof(argv[2], nullptr), msg, sizeof msg);
        std::printf("%s%s\n", ok ? "" : "refused: ", msg);
        if (!ok) return 1;
    } else if (argc >= 2) {
        std::printf("power | power reset | power calibrate <meter A>   (settings: 'settings power')\n");
        return 1;
    }
    Guard g;
    const core::PowerConfig& p = g_cfg.power;
    std::printf("supply %.0f W x %.2f - reserve %.0f W = budget %.0f W\n", p.supply_w,
                p.usable_fraction, p.reserve_w, p.budget_w());
    std::printf("heater rating %.0f W, surge x%.1f, start interval %.1f s, current gain %.4f\n",
                p.nominal_hot_w, p.surge_factor, p.start_interval_ms / 1000.0, g_cfg.ina_gain);
    for (int k = 0; k < kN; ++k)
        std::printf("K%d  cold %5.1f W  hot %5.1f W  %s%s\n", k + 1, g_live.cold_w[k], g_live.hot_w[k],
                    g_live.ch[k].relay_on ? "ON" : "off",
                    g_live.ch[k].queue_pos ? "  waiting" : "");
    return 0;
}

// alarms: the unacknowledged list (newest first); ack [id]: one, or all.
static int cmd_alarms(int, char**) {
    Alarm a[core::AlarmList::kCap];
    const int n = alarm_list(a, core::AlarmList::kCap);
    if (!n) std::printf("no unacknowledged alarms\n");
    for (int i = 0; i < n; ++i)
        std::printf("%3u  %-21s %s  %s\n", static_cast<unsigned>(a[i].id), a[i].title, a[i].line1, a[i].line2);
    return 0;
}

static int cmd_ack(int argc, char** argv) {
    if (argc > 1) {
        if (ack_alarm(static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)))) return 0;
        std::printf("no alarm %s (list them with 'alarms')\n", argv[1]);
        return 1;
    }
    ack_all_alarms();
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
    reg("settings", "List settings: settings [group or key prefix, e.g. ch2, power, wifi]", cmd_settings);
    reg("get", "One setting with its range or choices: get <key>", cmd_get);
    reg("set", "Change a setting: set <key> <value>", cmd_set);
    reg("ch", "Heating mode of one channel: ch <n> auto|man|stop", cmd_ch);
    reg("all", "All heaters: all set <C> | all auto | all stop", cmd_all);
    reg("wifi", "Wi-Fi mode, address, access point or home network", cmd_wifi);
    reg("i2cscan", "Scan the I2C bus", cmd_i2cscan);
    reg("relay", "Relay click test: relay <1-8> pulse [ms]", cmd_relay);
    reg("stop", "All heaters off (latched)", cmd_stop);
    reg("resume", "Release STOP", cmd_resume);
    reg("ow", "List 1-Wire DS18B20 sensors (id for 'set cj.top' / 'set chN.cj')", cmd_ow);
    reg("power", "Power budget and learned powers; power reset | power calibrate <meter A>", cmd_power);
    reg("alarms", "Unacknowledged alarms, newest first, with their ids", cmd_alarms);
    reg("ack", "Acknowledge alarms: ack [id]  (no id: all)", cmd_ack);
    esp_console_start_repl(repl);
}

}  // namespace app
