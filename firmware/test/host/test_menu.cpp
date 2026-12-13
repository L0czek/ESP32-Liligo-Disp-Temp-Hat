// Host tests for the panel settings menu (components/gfx/menu): navigation, editors,
// refusals, against the real settings table. Built with test_core, see that file.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "menu.h"
#include "screens.h"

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
    FakeHost() { env.cfg = &cfg; }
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
    ev(m, Ev::Rotate, 1);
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
    ev(m, Ev::Rotate, 5);  // Network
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
    ev(m, Ev::Rotate, 7);  // Service mode
    CHECK(ev(m, Ev::Push) == MenuExit::Service);
    CHECK(!m.active());
    // Power -> last line "Reset learned": BACK = no, CONFIRM = yes.
    m.open();
    ev(m, Ev::Rotate, 3);  // Power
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
    ev(m, Ev::Rotate, 7);  // Service mode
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
    ev(m, Ev::Rotate, 5);  // Network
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

// "Diagnostics" is the first line and leaves the menu for the diagnostics pages; going up
// from a group lands back on that group's line.
static void menu_diagnostics_line() {
    FakeHost h;
    Menu m(h);
    m.open();
    CHECK(ev(m, Ev::Push) == MenuExit::Diagnostics);
    CHECK(!m.active());
    m.open();
    ev(m, Ev::Rotate, 7);  // the last line
    CHECK(ev(m, Ev::Push) == MenuExit::Service);
    m.open();
    ev(m, Ev::Rotate, 3);  // Power
    ev(m, Ev::Push);
    ev(m, Ev::Back);
    ev(m, Ev::Push);       // Power again, not Safety
    ev(m, Ev::Back);
    ev(m, Ev::Rotate, -3);
    CHECK(ev(m, Ev::Push) == MenuExit::Diagnostics);
}

// The diagnostics pages: every line fits the 21-character panel; pages of at most 7 lines.
static void diag_pages() {
    gfx::DiagView v;
    v.nsensors = 3;
    v.s[0] = {"755449", 22.31f, "U8", 0};
    v.s[1] = {"755a03", 23.25f, "U7", 0};
    v.s[2] = {"998877", NAN, "c4+", 1234};
    v.nch = 2;
    v.ch[0] = {4, NAN, "OPEN", 22.5f, 'b'};
    v.ch[1] = {6, 22.2f, nullptr, 22.4f, 'b'};
    v.bus_v = 24.1f; v.amps = 2.0f; v.power_w = 48.2f;
    v.ina = v.max = v.pcf = v.oled = true;
    std::snprintf(v.addr, sizeof v.addr, "10.8.0.104");
    const int pages = gfx::diag_page_count(v);
    CHECK(pages == 3);
    char title[24], lines[7][24];
    int n = gfx::diag_page(v, 0, title, lines);
    CHECK(!std::strcmp(title, "1-Wire: 3 found") && n == 3);
    CHECK(!std::strcmp(lines[0], "755449  22.3 U8  ok"));
    CHECK(!std::strcmp(lines[2], "998877    -- c4+ e999"));
    n = gfx::diag_page(v, 1, title, lines);
    CHECK(!std::strcmp(title, "Thermocouples") && n == 2);
    CHECK(!std::strcmp(lines[0], "TC4 OPEN    cj 22.5b"));
    CHECK(!std::strcmp(lines[1], "TC6  22.2   cj 22.4b"));
    n = gfx::diag_page(v, 2, title, lines);
    CHECK(!std::strcmp(title, "Power & chips"));
    for (int p = 0; p < pages; ++p) {
        n = gfx::diag_page(v, p, title, lines);
        for (int i = 0; i < n; ++i) CHECK(std::strlen(lines[i]) <= 21);
    }
    // More channels than fit: a second Thermocouples page.
    v.nch = 8;
    for (int i = 0; i < 8; ++i) v.ch[i] = {i, 20.0f + i, nullptr, 22.0f, 'b'};
    CHECK(gfx::diag_page_count(v) == 4);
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
    menu_diagnostics_line();
    diag_pages();
    menu_actions_and_exit();
    menu_service_refused_during_stop();
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
