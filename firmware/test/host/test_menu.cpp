// Host tests for the panel settings menu (components/gfx/menu): navigation, editors,
// refusals, against the real settings table. Built with test_core, see that file.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "alarm_list.h"
#include "menu.h"

static int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++g_fail;                                                        \
        }                                                                    \
    } while (0)
#define NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

using gfx::Ev;
using gfx::Menu;
using gfx::MenuExit;

struct FakeHost : gfx::MenuHost {
    core::Settings cfg;
    core::Env env;
    int changes = 0;
    bool reset = false;
    float calibrated = NAN;
    bool stop = false;
    core::AlarmList alarms_;
    FakeHost() { env.cfg = &cfg; }
    int alarms(core::AlarmEntry* out, int max) override {
        int n = 0;
        for (; n < alarms_.count() && n < max; ++n) out[n] = alarms_.at(n);
        return n;
    }
    void ack_all_alarms() override { alarms_.ack_all(); }
    bool can_enter_service(char* msg, size_t n) override {
        if (stop) std::snprintf(msg, n, "resume from STOP first");
        return !stop;
    }
    void read(const std::function<void(const core::Env&)>& f) override { f(env); }
    core::Result change(const std::function<core::Result(core::Env&)>& f) override {
        ++changes;
        return f(env);
    }
    void reset_learned() override { reset = true; }
    bool calibrate_current(float a, char* msg, size_t n) override {
        calibrated = a;
        std::snprintf(msg, n, "gain 1.1000");
        return true;
    }
};

static MenuExit ev(Menu& m, Ev e, int n = 1) {
    MenuExit x = MenuExit::None;
    if (e == Ev::Rotate) {
        const int step = n > 0 ? 1 : -1;  // one detent per event: no acceleration
        for (int i = 0; i != n; i += step) x = m.event(Ev::Rotate, step);
        return x;
    }
    for (int i = 0; i < n; ++i) x = m.event(e, 0);
    return x;
}

// Top level -> Channels -> TCn -> the setting at index `line`.
static void to_channel_setting(Menu& m, int ch, int line) {
    m.open();
    ev(m, Ev::Push);            // Channels
    if (ch) ev(m, Ev::Rotate, ch);
    ev(m, Ev::Push);            // TCn
    if (line) ev(m, Ev::Rotate, line);
}

static void menu_navigates_to_channel_setting() {
    FakeHost h;
    Menu m(h);
    CHECK(!m.active());
    to_channel_setting(m, 2, 3);  // Fitted, Type, Setpoint, Max temp
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 5);
    ev(m, Ev::Push);
    NEAR(h.cfg.ch[2].max_c, 355.0f, 1e-6);
    CHECK(h.changes == 1);
    CHECK(m.active());
    gfx::Framebuffer fb;
    m.draw(fb, false);  // does not crash; drawing checked in render_screens
}

static void menu_fast_turn() {
    FakeHost h;
    Menu m(h);
    to_channel_setting(m, 0, 3);
    ev(m, Ev::Push);
    m.event(Ev::Rotate, 3);  // fast: x10
    ev(m, Ev::Push);
    NEAR(h.cfg.ch[0].max_c, 380.0f, 1e-6);
}

static void menu_back_does_not_write() {
    FakeHost h;
    Menu m(h);
    to_channel_setting(m, 2, 3);
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 5);
    h.cfg.ch[2].max_c = 300;  // changed meanwhile from the web page
    ev(m, Ev::Back);
    NEAR(h.cfg.ch[2].max_c, 300.0f, 1e-6);
    CHECK(h.changes == 0);
    CHECK(m.active());
}

static void menu_refusal_shown() {
    FakeHost h;
    h.env.heating[1] = true;
    Menu m(h);
    to_channel_setting(m, 1, 1);  // Type
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, -1);
    ev(m, Ev::Push);
    CHECK(h.cfg.ch[1].tc_type == 3);
    CHECK(!std::strcmp(m.message(), "stop TC1 first"));
    ev(m, Ev::Rotate, 1);  // the message stays until the next event
    CHECK(!m.message()[0]);
}

static void menu_toggle_and_choice() {
    FakeHost h;
    Menu m(h);
    to_channel_setting(m, 0, 0);  // Fitted
    ev(m, Ev::Push);
    CHECK(h.cfg.ch[0].enabled);
    ev(m, Ev::Confirm);  // CONFIRM works like push
    CHECK(!h.cfg.ch[0].enabled);
    ev(m, Ev::Rotate, 1);  // Type
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, -1);  // K -> J
    ev(m, Ev::Push);
    CHECK(h.cfg.ch[0].tc_type == 2);
    ev(m, Ev::Push);  // choice list again, cancelled
    ev(m, Ev::Rotate, 2);
    ev(m, Ev::Back);
    CHECK(h.cfg.ch[0].tc_type == 2);
}

static void menu_password_editor() {
    FakeHost h;
    std::strcpy(h.env.wifi_pass, "oldpass99");
    Menu m(h);
    m.open();
    ev(m, Ev::Rotate, 4);  // Network
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 6);  // AP password
    ev(m, Ev::Push);
    for (int i = 0; i < 8; ++i) {  // a b c ... h
        if (i) ev(m, Ev::Rotate, 1);
        ev(m, Ev::Push);
    }
    ev(m, Ev::Push);          // one 'h' too many
    ev(m, Ev::Back);          // deletes it
    ev(m, Ev::Confirm);
    CHECK(!std::strcmp(h.env.wifi_pass, "abcdefgh"));
    CHECK(std::strstr(m.message(), "reboot") != nullptr);
    // Too short: refused, stays in the editor? No: the refusal shows, the password stays.
    ev(m, Ev::Push);
    ev(m, Ev::Push);
    ev(m, Ev::Confirm);
    CHECK(!std::strcmp(h.env.wifi_pass, "abcdefgh"));
    CHECK(m.message()[0]);
    // BACK on an empty editor cancels it.
    ev(m, Ev::Push);
    ev(m, Ev::Back);
    CHECK(m.active());
    CHECK(ev(m, Ev::Back) == MenuExit::None);  // up to the top level
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
}

static void menu_actions_and_exit() {
    FakeHost h;
    Menu m(h);
    m.open();
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
    CHECK(!m.active());
    m.open();
    ev(m, Ev::Rotate, 6);  // Service mode
    CHECK(ev(m, Ev::Push) == MenuExit::Service);
    CHECK(!m.active());
    // Power -> last line "Reset learned": BACK = no, CONFIRM = yes.
    m.open();
    ev(m, Ev::Rotate, 2);
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 20);  // past the end: stays on the last line
    ev(m, Ev::Push);
    ev(m, Ev::Back);
    CHECK(!h.reset);
    ev(m, Ev::Push);
    ev(m, Ev::Confirm);
    CHECK(h.reset);
    // Sensors -> last line "Calibrate I": enter 2.20 A.
    ev(m, Ev::Back);
    ev(m, Ev::Rotate, -1);
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 20);
    ev(m, Ev::Push);
    m.event(Ev::Rotate, 12);  // fast: 12 x 0.1 from 1.00
    ev(m, Ev::Push);
    NEAR(h.calibrated, 2.2f, 1e-4);
    CHECK(!std::strcmp(m.message(), "gain 1.1000"));
}

static void menu_service_refused_during_stop() {
    FakeHost h;
    h.stop = true;
    Menu m(h);
    m.open();
    ev(m, Ev::Rotate, 6);  // Service mode
    CHECK(ev(m, Ev::Push) == MenuExit::None);
    CHECK(m.active());
    CHECK(!std::strcmp(m.message(), "resume from STOP first"));
}

// Opening a text setting shows its value; CONFIRM with nothing typed keeps it.
static void menu_text_confirm_empty_keeps() {
    FakeHost h;
    std::strcpy(h.env.home_ssid, "My Net");
    Menu m(h);
    m.open();
    ev(m, Ev::Rotate, 4);  // Network
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 4);  // Home network
    ev(m, Ev::Push);
    ev(m, Ev::Confirm);
    CHECK(!std::strcmp(h.env.home_ssid, "My Net"));
    CHECK(!std::strcmp(m.message(), "unchanged"));
}

// Opened from the heater list: Channels, on that heater; BACK closes (back to the list).
static void menu_open_at_channels() {
    FakeHost h;
    Menu m(h);
    m.open_channels(5);
    CHECK(m.active());
    ev(m, Ev::Push);  // TC5's page
    ev(m, Ev::Rotate, 3);  // Max temp
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 1);
    ev(m, Ev::Push);
    CHECK(h.cfg.ch[5].max_c == 351.0f);
    CHECK(ev(m, Ev::Back) == MenuExit::None);  // up to Channels
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
}

// Opened from a heater's screen: that heater's page; BACK closes (back to the heater).
static void menu_open_at_channel() {
    FakeHost h;
    Menu m(h);
    m.open_channel(2);
    ev(m, Ev::Rotate, 3);  // Max temp of TC2
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, -1);
    ev(m, Ev::Push);
    CHECK(h.cfg.ch[2].max_c == 349.0f);
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
    // Opening at the top again starts at the top.
    m.open();
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
}

// Unacknowledged alarms: an "Alarms" line first on the top level; each one can be shown
// again (the app draws its popup), or all acknowledged.
static void menu_alarms() {
    FakeHost h;
    Menu m(h);
    m.open();
    CHECK(ev(m, Ev::Push) == MenuExit::None);  // no alarms: line 0 is Channels
    ev(m, Ev::Back);
    ev(m, Ev::Back);
    const uint32_t a = h.alarms_.post(2, "ALARM  TC2", "Thermocouple OPEN", "Heater K3 is OFF");
    h.alarms_.post(-1, "POWER", "OVERLOAD", "");
    m.open();
    ev(m, Ev::Push);           // Alarms
    ev(m, Ev::Rotate, 1);      // the older one
    CHECK(ev(m, Ev::Push) == MenuExit::Alarm && m.alarm_id() == a);
    CHECK(m.active());         // the popup goes over the menu
    ev(m, Ev::Rotate, 5);      // past the end: "Ack all"
    ev(m, Ev::Push);
    CHECK(h.alarms_.count() == 0);
    // Back on the top level, which no longer has the Alarms line.
    CHECK(ev(m, Ev::Push) == MenuExit::None);  // Channels
    CHECK(ev(m, Ev::Back) == MenuExit::None);
    CHECK(ev(m, Ev::Back) == MenuExit::Closed);
}

// BACK from a group returns to that group's line, with or without the Alarms line.
static void menu_back_to_group_line_with_alarms() {
    FakeHost h;
    h.alarms_.post(-1, "POWER", "", "");
    Menu m(h);
    m.open();
    ev(m, Ev::Rotate, 3);  // Alarms, Channels, Sensors, Power
    ev(m, Ev::Push);
    ev(m, Ev::Back);
    ev(m, Ev::Push);       // Power again, not Safety
    ev(m, Ev::Rotate, 4);  // Supply, ..., Surge (index 4) — any Power line will do
    const float before = h.cfg.power.surge_factor;
    ev(m, Ev::Push);
    ev(m, Ev::Rotate, 1);
    ev(m, Ev::Push);
    CHECK(h.cfg.power.surge_factor != before);  // a Power line was edited
}

int main() {
    std::printf("menu\n");
    menu_navigates_to_channel_setting();
    menu_fast_turn();
    menu_back_does_not_write();
    menu_refusal_shown();
    menu_toggle_and_choice();
    menu_password_editor();
    menu_text_confirm_empty_keeps();
    menu_open_at_channels();
    menu_open_at_channel();
    menu_alarms();
    menu_back_to_group_line_with_alarms();
    menu_actions_and_exit();
    menu_service_refused_during_stop();
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
