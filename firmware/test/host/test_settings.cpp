// Host tests for the settings table (components/core/setting_table): keys, ranges,
// parsing, choices, refusals. Built with test_core, see that file.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "setting_table.h"

static int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_fail;                                                        \
        }                                                                    \
    } while (0)
#define NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

using core::Env;
using core::Ref;
using core::Result;
using core::Settings;

struct Fixture {
    Settings cfg;
    Env env;
    Fixture() { env.cfg = &cfg; }
};

static Ref ref(const char* key) {
    Ref r{-1, -1};
    if (!core::find(key, &r)) std::printf("FAIL: no setting %s\n", key), ++g_fail;
    return r;
}

static bool fmt_is(const Env& e, const char* key, const char* want) {
    char b[80];
    core::format(ref(key), e, b, sizeof b);
    if (std::strcmp(b, want)) std::printf("  %s formats as \"%s\", want \"%s\"\n", key, b, want);
    return !std::strcmp(b, want);
}

static void keys_round_trip() {
    CHECK(core::ref_count() > 9 * 8);
    for (int i = 0; i < core::ref_count(); ++i) {
        const Ref r = core::ref_at(i);
        char k[40];
        core::key_of(r, k, sizeof k);
        Ref back{-1, -1};
        CHECK(core::find(k, &back));
        CHECK(back.def == r.def && back.ch == r.ch);
    }
    Ref r{-1, -1};
    CHECK(core::find("ch2.tc_type", &r) && r.ch == 2);
    CHECK(!core::find("ch8.max", &r));
    CHECK(!core::find("ch.max", &r));
    CHECK(!core::find("nope", &r));
    CHECK(!core::find("power.supply.x", &r));
    char g[40];
    core::group_of(ref("ch2.max"), g, sizeof g);
    CHECK(!std::strcmp(g, "Channels/TC2"));
    core::group_of(ref("power.supply"), g, sizeof g);
    CHECK(!std::strcmp(g, "Power"));
    core::group_of(ref("cj.top"), g, sizeof g);
    CHECK(!std::strcmp(g, "Sensors"));
    // Channel settings first, in channel order.
    CHECK(core::ref_at(0).ch == 0);
    CHECK(core::ref_at(core::ref_count() - 1).ch == -1);
    for (int i = 0; i < core::ref_count(); ++i) CHECK(std::strlen(core::info(core::ref_at(i)).label) <= 12);
}

static void numbers_and_ranges() {
    Fixture f;
    Result r = core::set_text(ref("ch3.max"), f.env, "400");
    CHECK(r.ok && r.cfg_changed && !r.reboot);
    NEAR(f.cfg.ch[3].max_c, 400.0f, 1e-6);
    r = core::set_number(ref("ch3.max"), f.env, 2000);
    CHECK(!r.ok && !r.cfg_changed);
    NEAR(f.cfg.ch[3].max_c, 400.0f, 1e-6);
    r = core::set_text(ref("power.interval"), f.env, "2.5");
    CHECK(r.ok);
    CHECK(f.cfg.power.start_interval_ms == 2500);
    CHECK(fmt_is(f.env, "power.interval", "2.5s"));
    NEAR(core::get_number(ref("power.interval"), f.env), 2.5f, 1e-6);
    f.cfg.sleep_s = 0;
    CHECK(fmt_is(f.env, "display.sleep", "never"));
    f.cfg.sleep_s = 600;
    CHECK(fmt_is(f.env, "display.sleep", "600s"));
    r = core::set_text(ref("safety.runaway_s"), f.env, "0");  // raw ranges: 0 allowed
    CHECK(r.ok && f.cfg.runaway_s == 0);
    r = core::set_text(ref("ch1.manual"), f.env, "40");
    CHECK(r.ok && f.cfg.ch[1].manual_pct == 40);
    CHECK(fmt_is(f.env, "ch1.manual", "40%"));
    r = core::set_text(ref("safety.stale"), f.env, "1.5");
    CHECK(r.ok && f.cfg.stale_ms == 1500);
    CHECK(fmt_is(f.env, "ch0.max", "350C"));
    CHECK(fmt_is(f.env, "ina.gain", "1.0000"));
}

static void setpoint_vs_max() {
    Fixture f;
    f.cfg.ch[0].max_c = 350;
    Result r = core::set_number(ref("ch0.setpoint"), f.env, 360);
    CHECK(!r.ok && r.msg[0]);
    f.cfg.ch[0].setpoint_c = 180;
    r = core::set_number(ref("ch0.max"), f.env, 100);
    CHECK(r.ok);
    NEAR(f.cfg.ch[0].setpoint_c, 100.0f, 1e-6);
}

static void parse_rejects_junk() {
    for (const char* bad : {"abc", "12x", "", " ", "nan", "inf"}) {
        Fixture f;
        const Result r = core::set_text(ref("ch2.max"), f.env, bad);
        CHECK(!r.ok && !r.cfg_changed && r.msg[0]);
        NEAR(f.cfg.ch[2].max_c, 350.0f, 1e-6);
    }
    Fixture f;
    CHECK(!core::set_text(ref("ch2.fitted"), f.env, "maybe").ok);
    CHECK(!core::set_text(ref("ch2.tc_type"), f.env, "X").ok);
    CHECK(!core::set_text(ref("ch2.tc_type"), f.env, "").ok);
    CHECK(f.cfg.ch[2].tc_type == 3);
}

static void toggles_and_choices() {
    Fixture f;
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "on").ok && f.cfg.ch[1].enabled);
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "off").ok && !f.cfg.ch[1].enabled);
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "1").ok && f.cfg.ch[1].enabled);
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "0").ok && !f.cfg.ch[1].enabled);
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "yes").ok && f.cfg.ch[1].enabled);
    CHECK(core::set_text(ref("ch1.fitted"), f.env, "no").ok && !f.cfg.ch[1].enabled);
    CHECK(core::choice_count(ref("ch1.fitted"), f.env) == 2);
    CHECK(core::set_choice(ref("ch1.fitted"), f.env, 1).ok && f.cfg.ch[1].enabled);
    CHECK(fmt_is(f.env, "ch1.fitted", "yes"));
    CHECK(core::set_text(ref("ch1.tc_type"), f.env, "j").ok && f.cfg.ch[1].tc_type == 2);
    CHECK(core::choice_count(ref("ch1.tc_type"), f.env) == 8);
    CHECK(core::choice_index(ref("ch1.tc_type"), f.env) == 2);
    CHECK(fmt_is(f.env, "ch1.tc_type", "J"));
    char b[20];
    core::choice_text(ref("ch1.tc_type"), f.env, 7, b, sizeof b);
    CHECK(!std::strcmp(b, "T"));
    CHECK(core::set_choice(ref("ch1.tc_type"), f.env, 0).ok && f.cfg.ch[1].tc_type == 0);
    CHECK(!core::set_choice(ref("ch1.tc_type"), f.env, 8).ok);
    CHECK(core::set_text(ref("display.rotate"), f.env, "on").ok && f.cfg.rotate);
}

static void info_is_read_only() {
    Fixture f;
    const Result r = core::set_text(ref("power.budget"), f.env, "1");
    CHECK(!r.ok && !std::strcmp(r.msg, "read-only"));
    CHECK(fmt_is(f.env, "power.budget", "440W"));
    f.cfg.learned_cold_w[4] = 95.4f;
    CHECK(fmt_is(f.env, "ch4.cold_w", "95W"));
    f.env.ssid = "hat-C6C9";
    CHECK(fmt_is(f.env, "wifi.ssid", "hat-C6C9"));
}

static const uint64_t kA = 0xa7000011755a0328ULL;  // U7 on this unit
static const uint64_t kB = 0xbf00001175544928ULL;  // a probe
static const uint64_t kC = 0x1200001199887728ULL;  // not on the bus

static void sensor_choices() {
    Fixture f;
    const core::SensorSeen seen[] = {{kA, 25.1f}, {kB, 23.4f}};
    f.env.sensors = seen;
    f.env.nsensors = 2;
    f.cfg.cj_top_rom = kA;
    CHECK(core::choice_count(ref("ch0.cj"), f.env) == 3);
    char b[40], id[12];
    core::choice_text(ref("ch0.cj"), f.env, 0, b, sizeof b);
    CHECK(!std::strcmp(b, "board"));
    core::choice_text(ref("ch0.cj"), f.env, 1, b, sizeof b);
    CHECK(!std::strcmp(b, "internal"));
    core::choice_text(ref("ch0.cj"), f.env, 2, b, sizeof b);
    CHECK(!std::strcmp(b, "755449 23.4C"));
    core::sensor_id(kB, id, sizeof id);
    CHECK(!std::strcmp(id, "755449"));
    Result r = core::set_text(ref("ch0.cj"), f.env, id);
    CHECK(r.ok && r.cfg_changed && f.cfg.ch[0].cj_ref == kB);
    CHECK(fmt_is(f.env, "ch0.cj", "755449"));
    CHECK(core::set_text(ref("ch0.cj"), f.env, "internal").ok && f.cfg.ch[0].cj_ref == core::kCjInternal);
    CHECK(core::set_text(ref("ch0.cj"), f.env, "bf00001175544928").ok && f.cfg.ch[0].cj_ref == kB);
    r = core::set_text(ref("ch1.cj"), f.env, "a7000011755a0328");
    CHECK(!r.ok && !std::strcmp(r.msg, "that is U7/U8"));
    CHECK(f.cfg.ch[1].cj_ref == core::kCjBoard);
    r = core::set_text(ref("cj.bottom"), f.env, id);
    CHECK(!r.ok && !std::strcmp(r.msg, "TC0's probe"));
    r = core::set_text(ref("cj.bottom"), f.env, "755a03");  // already U7
    CHECK(!r.ok && !std::strcmp(r.msg, "that is U7"));
    // U7/U8 lists: none, then sensors that are not probes and not the other one.
    CHECK(core::choice_count(ref("cj.top"), f.env) == 2);
    core::choice_text(ref("cj.top"), f.env, 0, b, sizeof b);
    CHECK(!std::strcmp(b, "none"));
    CHECK(core::choice_index(ref("cj.top"), f.env) == 1);
    CHECK(core::set_text(ref("cj.top"), f.env, "none").ok && f.cfg.cj_top_rom == 0);
    CHECK(fmt_is(f.env, "cj.top", "none"));
}

static void sensor_missing_still_shown() {
    Fixture f;
    const core::SensorSeen seen[] = {{kB, 23.4f}};
    f.env.sensors = seen;
    f.env.nsensors = 1;
    f.cfg.ch[3].cj_ref = kC;
    CHECK(fmt_is(f.env, "ch3.cj", "998877"));
    const int i = core::choice_index(ref("ch3.cj"), f.env);
    CHECK(i == 3 && core::choice_count(ref("ch3.cj"), f.env) == 4);
    char b[40];
    core::choice_text(ref("ch3.cj"), f.env, i, b, sizeof b);
    CHECK(!std::strcmp(b, "998877 --"));
    f.cfg.ch[3].cj_ref = core::kCjBoard;
    CHECK(core::choice_count(ref("ch3.cj"), f.env) == 3);  // gone from the list once unused
    f.cfg.ch[3].cj_ref = kC;
    CHECK(core::set_choice(ref("ch3.cj"), f.env, i).ok && f.cfg.ch[3].cj_ref == kC);
    f.cfg.cj_bottom_rom = kC;
    f.cfg.ch[3].cj_ref = core::kCjBoard;
    CHECK(fmt_is(f.env, "cj.bottom", "998877"));
}

static void refused_while_heating() {
    Fixture f;
    f.env.heating[2] = true;
    for (const char* k : {"ch2.tc_type", "ch2.fitted", "ch2.cj"}) {
        const Result r = core::set_text(ref(k), f.env, k[4] == 't' ? "J" : k[4] == 'f' ? "on" : "internal");
        CHECK(!r.ok && !std::strcmp(r.msg, "stop TC2 first"));
    }
    CHECK(f.cfg.ch[2].tc_type == 3 && !f.cfg.ch[2].enabled && f.cfg.ch[2].cj_ref == core::kCjBoard);
    CHECK(core::set_choice(ref("ch2.tc_type"), f.env, 0).msg[0] == 's');
    CHECK(core::set_text(ref("ch2.setpoint"), f.env, "120").ok);
    CHECK(core::set_text(ref("ch3.tc_type"), f.env, "J").ok);
    f.env.heating[0] = true;
    Result r = core::set_text(ref("cj.top"), f.env, "none");
    CHECK(!r.ok && !std::strcmp(r.msg, "stop TC0, TC2 first"));
    f.env.heating[2] = false;
    f.cfg.ch[0].cj_ref = core::kCjInternal;
    CHECK(core::set_text(ref("cj.top"), f.env, "none").ok);
    f.env.heating[2] = true;
    r = core::set_text(ref("cj.bottom"), f.env, "none");
    CHECK(!r.ok && !std::strcmp(r.msg, "stop TC2 first"));
}

static void wifi_text() {
    Fixture f;
    std::strcpy(f.env.wifi_pass, "oldpass99");
    Result r = core::set_text(ref("wifi.pass"), f.env, "short");
    CHECK(!r.ok && !std::strcmp(f.env.wifi_pass, "oldpass99"));
    r = core::set_text(ref("wifi.pass"), f.env, "12345678");
    CHECK(r.ok && r.wifi_changed && !r.cfg_changed && r.reboot);
    CHECK(!std::strcmp(f.env.wifi_pass, "12345678"));
    CHECK(!core::set_text(ref("wifi.pass"), f.env,
                          "0123456789012345678901234567890123456789012345678901234567890123").ok);
    r = core::set_text(ref("wifi.on"), f.env, "off");
    CHECK(r.ok && !f.env.wifi_on && r.reboot && r.wifi_changed);
}

static void wifi_client_texts() {
    Fixture f;
    // Mode: a choice, applies after a reboot, stored with the Wi-Fi keys.
    Result r = core::set_text(ref("wifi.mode"), f.env, "client");
    CHECK(r.ok && f.env.wifi_client && r.wifi_changed && !r.cfg_changed && r.reboot);
    CHECK(fmt_is(f.env, "wifi.mode", "client"));
    CHECK(core::set_text(ref("wifi.mode"), f.env, "AP").ok && !f.env.wifi_client);
    CHECK(!core::set_text(ref("wifi.mode"), f.env, "station").ok);
    // Home network name: stored as typed, spaces and & included; up to 32 characters.
    r = core::set_text(ref("wifi.home"), f.env, "My Net & Co");
    CHECK(r.ok && r.wifi_changed && r.reboot && !std::strcmp(f.env.home_ssid, "My Net & Co"));
    CHECK(fmt_is(f.env, "wifi.home", "My Net & Co"));
    CHECK(!core::set_text(ref("wifi.home"), f.env, "012345678901234567890123456789012").ok);
    CHECK(core::set_text(ref("wifi.home"), f.env, "").ok && !f.env.home_ssid[0]);
    // Home password: empty (open network) or 8..63.
    CHECK(core::set_text(ref("wifi.home_pass"), f.env, "").ok);
    r = core::set_text(ref("wifi.home_pass"), f.env, "short");
    CHECK(!r.ok && !f.env.home_pass[0]);
    CHECK(core::set_text(ref("wifi.home_pass"), f.env, "8 chars!").ok &&
          !std::strcmp(f.env.home_pass, "8 chars!"));
    // The AP password still refuses empty.
    CHECK(!core::set_text(ref("wifi.pass"), f.env, "").ok);
    // Hostname: letters, digits, '-', not at either end, 1..32.
    std::strcpy(f.env.hostname, "hat");
    CHECK(core::set_text(ref("wifi.hostname"), f.env, "hat-2").ok && !std::strcmp(f.env.hostname, "hat-2"));
    for (const char* bad : {"-hat", "hat-", "my hat", "", "hat.local", "012345678901234567890123456789012"}) {
        r = core::set_text(ref("wifi.hostname"), f.env, bad);
        CHECK(!r.ok);
    }
    CHECK(!std::strcmp(f.env.hostname, "hat-2"));
    // The address line is read-only and shows what the caller put in Env.
    f.env.address = "192.168.1.23";
    CHECK(fmt_is(f.env, "wifi.ip", "192.168.1.23"));
    CHECK(!core::set_text(ref("wifi.ip"), f.env, "1.2.3.4").ok);
}

// Every setting explains itself (web page, console `get`): present, a sentence, not a novel.
static void every_setting_has_help() {
    for (int i = 0; i < core::ref_count(); ++i) {
        const core::Ref r = core::ref_at(i);
        const char* h = core::info(r).help;
        char key[32];
        core::key_of(r, key, sizeof key);
        if (!h || std::strlen(h) < 20 || std::strlen(h) > 240) {
            std::printf("FAIL: help for %s: %s\n", key, h ? h : "(none)");
            ++g_fail;
        }
    }
    Fixture f;
    char b[1024];
    core::to_json(ref("power.surge"), f.env, b, sizeof b);
    CHECK(std::strstr(b, "\"help\":\"") != nullptr);
}

static void url_decode_cases() {
    char a[] = "a%26b+c%25";
    core::url_decode(a);
    CHECK(!std::strcmp(a, "a&b c%"));
    char b[] = "%2";
    core::url_decode(b);
    CHECK(!std::strcmp(b, "%2"));
    char c[] = "%zz%41";
    core::url_decode(c);
    CHECK(!std::strcmp(c, "%zzA"));
}

static void calibration() {
    NEAR(core::calibrated_gain(1.0f, 2.0f, 2.2f), 1.1f, 1e-6);
    CHECK(std::isnan(core::calibrated_gain(1.0f, 0.3f, 2.2f)));
    CHECK(std::isnan(core::calibrated_gain(1.0f, 2.0f, 0.0f)));
}

static void json_entries() {
    Fixture f;
    std::strcpy(f.env.wifi_pass, "a\"b\\c");
    char b[1024];
    CHECK(core::to_json(ref("wifi.pass"), f.env, b, sizeof b) > 0);
    CHECK(std::strstr(b, "\"key\":\"wifi.pass\"") != nullptr);
    CHECK(std::strstr(b, "\"value\":\"a\\\"b\\\\c\"") != nullptr);
    CHECK(std::strstr(b, "\"kind\":\"text\"") != nullptr);
    CHECK(std::strstr(b, "\"reboot\":true") != nullptr);
    CHECK(b[0] == '{' && b[std::strlen(b) - 1] == '}');
    CHECK(core::to_json(ref("ch2.max"), f.env, b, sizeof b) > 0);
    CHECK(std::strstr(b, "\"group\":\"Channels/TC2\"") != nullptr);
    CHECK(std::strstr(b, "\"num\":350") != nullptr);
    CHECK(std::strstr(b, "\"min\":0,\"max\":1800,\"step\":1") != nullptr);
    CHECK(core::to_json(ref("ch2.tc_type"), f.env, b, sizeof b) > 0);
    CHECK(std::strstr(b, "\"choices\":[\"B\",\"E\",\"J\",\"K\",\"N\",\"R\",\"S\",\"T\"],\"index\":3") != nullptr);
    CHECK(core::to_json(ref("ch2.tc_type"), f.env, b, 40) < 0);  // does not fit: refused, not cut
}

// U7/U8 unassigned: the board reference is the mean of the sensors no channel uses as a
// probe, so a channel's cj change alters every board-referenced channel's measurement.
static void cj_change_with_auto_board_pair() {
    Fixture f;
    const core::SensorSeen seen[] = {{kA, 25.1f}, {kB, 23.4f}, {kC, 22.8f}};
    f.env.sensors = seen;
    f.env.nsensors = 3;
    f.cfg.ch[5].cj_ref = kC;  // TC5's probe; A and B make up the board pair
    f.env.heating[0] = true;  // TC0 heats on the board reference
    Result r = core::set_text(ref("ch5.cj"), f.env, "board");
    CHECK(!r.ok && !std::strcmp(r.msg, "stop TC0 first"));
    r = core::set_text(ref("ch5.cj"), f.env, "755a03");
    CHECK(!r.ok && !std::strcmp(r.msg, "stop TC0 first"));
    CHECK(f.cfg.ch[5].cj_ref == kC);
    CHECK(core::set_text(ref("ch5.cj"), f.env, "internal").ok == false);
    f.cfg.cj_top_rom = kA;  // assigned: the pair no longer depends on probes
    f.cfg.cj_bottom_rom = kB;
    CHECK(core::set_text(ref("ch5.cj"), f.env, "internal").ok);
    f.cfg.cj_top_rom = f.cfg.cj_bottom_rom = 0;
    f.cfg.ch[5].cj_ref = core::kCjBoard;  // board <-> internal touches no sensor
    CHECK(core::set_text(ref("ch5.cj"), f.env, "internal").ok);
}

int main() {
    std::printf("settings table\n");
    keys_round_trip();
    numbers_and_ranges();
    setpoint_vs_max();
    parse_rejects_junk();
    toggles_and_choices();
    info_is_read_only();
    sensor_choices();
    sensor_missing_still_shown();
    refused_while_heating();
    wifi_text();
    wifi_client_texts();
    every_setting_has_help();
    url_decode_cases();
    calibration();
    json_entries();
    cj_change_with_auto_board_pair();
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
