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

int main() {
    std::printf("settings table\n");
    keys_round_trip();
    numbers_and_ranges();
    setpoint_vs_max();
    parse_rejects_junk();
    toggles_and_choices();
    info_is_read_only();
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
