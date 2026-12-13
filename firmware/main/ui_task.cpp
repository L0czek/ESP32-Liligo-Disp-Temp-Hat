// Front panel: input events, screens, display care. Design: firmware/UI.md.
// All heaters (main screen), Home (heater list), Channel (setpoint / mode / manual duty), the settings menu
// (hold push on the main screen or on STOP; gfx/menu.h), Service mode, confirm dialog, alarm
// popup, STOP (BACK held 2 s from anywhere), dimming and sleep.
// Not yet: QR code, pixel shift.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "app.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "framebuffer.h"
#include "menu.h"
#include "settings_access.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "screens.h"

namespace app {

static const char* TAG = "ui";

// ------------------------------------------------------------------ input events
using gfx::Ev;

struct Button {
    bool stable = false;  // pressed (debounced)
    int count = 0;
    uint32_t down_ms = 0;
    bool long_fired = false;
    // Feed the raw "pressed" level every tick; returns short / long events.
    Ev feed(bool pressed, uint32_t now, Ev short_ev, Ev long_ev, uint32_t long_ms) {
        if (pressed != stable) {
            if (++count >= 2) {  // 2 ticks of 20 ms = debounced
                stable = pressed;
                count = 0;
                if (pressed) {
                    down_ms = now;
                    long_fired = false;
                } else if (!long_fired) {
                    return short_ev;
                }
            }
        } else {
            count = 0;
        }
        if (stable && !long_fired && long_ev != Ev::None && now - down_ms >= long_ms) {
            long_fired = true;
            return long_ev;
        }
        return Ev::None;
    }
};

// ------------------------------------------------------------------ screen state
enum class Screen { Home, Channel, Confirm, ServiceEnter, Service, All };

static Screen s_screen = Screen::All;  // main screen: the whole object
static int s_sel = 0;        // Home: highlighted channel
static int s_svc_sel = 0;    // Service: highlighted heater
static bool s_diag = false;  // diagnostics pages open (over any screen, as the menu)
static bool s_diag_menu = false;  // opened from the menu: BACK returns there, else to the screen
static int s_diag_page = 0;

static void open_diag(bool from_menu) {
    s_diag = true;
    s_diag_menu = from_menu;
    s_diag_page = 0;
}
static int s_field = 0;      // Channel: 0 setpoint, 1 mode, 2 manual duty
static bool s_editing = false;
static float s_edit_sp = 0;
static Mode s_edit_mode = Mode::Off;
static int s_edit_pct = 0;
static bool s_alarm_shown = false;
static uint32_t s_alarm_since = 0;  // when the popup appeared
static Alarm s_alarm;
static gfx::Framebuffer s_fb;

// The settings menu reaches the firmware through settings_access (lock, NVS, Wi-Fi keys).
struct AppMenuHost : gfx::MenuHost {
    void read(const std::function<void(const core::Env&)>& f) override { read_settings(f); }
    core::Result change(const std::function<core::Result(core::Env&)>& f) override {
        return change_setting(f);
    }
    void reset_learned() override { app::reset_learned(); }
    bool calibrate_current(float a, char* msg, size_t n) override { return app::calibrate_current(a, msg, n); }
    // The STOP screen owns CONFIRM, which the service dialog needs.
    bool can_enter_service(char* msg, size_t n) override {
        Guard g;
        if (g_live.stop) std::snprintf(msg, n, "resume from STOP first");
        return !g_live.stop;
    }
};
static AppMenuHost s_menu_host;
static gfx::Menu s_menu(s_menu_host);

static int field_count(int n) {
    Guard g;
    return g_live.ch[n].mode == Mode::Manual ? 3 : 2;
}

static void begin_edit() {
    Guard g;
    s_edit_sp = g_cfg.ch[s_sel].setpoint_c;
    s_edit_mode = g_live.ch[s_sel].mode;
    s_edit_pct = g_cfg.ch[s_sel].manual_pct;
    s_editing = true;
}

static void store_edit() {
    s_editing = false;
    if (s_field == 0) {
        {
            Guard g;
            g_cfg.ch[s_sel].setpoint_c = std::fmin(s_edit_sp, g_cfg.ch[s_sel].max_c);
        }
        settings_save();
    } else if (s_field == 1) {
        if (s_edit_mode == Mode::Off)
            set_mode(s_sel, Mode::Off);
        else
            s_screen = Screen::Confirm;  // "Heat TCn (Kn+1)?"
    } else if (s_field == 2) {
        {
            Guard g;
            g_cfg.ch[s_sel].manual_pct = static_cast<uint8_t>(s_edit_pct);
        }
        settings_save();
    }
}

static bool s_sp_pending = false;  // main-screen setpoint turned, not stored yet
static uint32_t s_sp_turn_ms = 0;

// Common setpoint: the first enabled channel's (they are set together).
static float plate_setpoint() {
    Guard g;
    for (int n = 0; n < kN; ++n)
        if (g_cfg.ch[n].enabled) return g_cfg.ch[n].setpoint_c;
    return g_cfg.ch[0].setpoint_c;
}

static bool plate_heating() {
    Guard g;
    for (int n = 0; n < kN; ++n)
        if (g_cfg.ch[n].enabled && g_live.ch[n].mode != Mode::Off) return true;
    return false;
}

static void handle(Ev ev, int detents) {
    // Alarm popup on top of everything, until acknowledged here or on the web / console.
    // Any key acknowledges, but not in its first 0.6 s: a key meant for the screen
    // underneath (start, edit) must not acknowledge an alarm nobody has read yet.
    // (BACK held for STOP never reaches here as a BACK.)
    if (s_alarm_shown) {
        const bool key = ev == Ev::Push || ev == Ev::Confirm || ev == Ev::Back;
        if (key && now_ms() - s_alarm_since >= 600) {
            ack_alarm(s_alarm.id);
            s_alarm_shown = false;  // the next one, if any, shows on the next tick
        }
        return;
    }
    // Settings menu on top of the screens (also over STOP: with every heater off it is the
    // safest time to change settings). BACK held 2 s is STOP before events get here.
    // Diagnostics pages: turn = page, BACK = back where they were opened from.
    if (s_diag) {
        if (ev == Ev::Rotate) s_diag_page += detents;
        if (ev == Ev::Back) {
            s_diag = false;
            if (s_diag_menu) s_menu.open();
        }
        return;
    }
    if (s_menu.active()) {
        const gfx::MenuExit x = s_menu.event(ev, detents);
        if (x == gfx::MenuExit::Service) s_screen = Screen::ServiceEnter;
        if (x == gfx::MenuExit::Diagnostics) open_diag(true);
        if (x == gfx::MenuExit::Heaters) {
            s_screen = Screen::Home;  // a screen, not a page of the menu: BACK = main screen
            s_field = 0;
            s_editing = false;
        }
        return;
    }
    bool stopped;
    {
        Guard g;
        stopped = g_live.stop;
    }
    if (stopped) {
        if (ev == Ev::PushLong) {
            s_menu.open();
            return;
        }
        static uint32_t first_con = 0;
        if (ev == Ev::Confirm) {  // two CONFIRMs within 5 s resume
            const uint32_t now = now_ms();
            if (first_con && now - first_con < 5000) {
                request_resume();
                first_con = 0;
            } else {
                first_con = now;
            }
        }
        return;
    }
    switch (s_screen) {
        case Screen::Home:
            if (ev == Ev::Rotate) s_sel = ((s_sel + detents) % kN + kN) % kN;
            if (ev == Ev::Push) {
                s_screen = Screen::Channel;
                s_field = 0;
                s_editing = false;
            } else if (ev == Ev::Confirm) {
                open_diag(false);
            } else if (ev == Ev::PushLong) {
                s_menu.open_channels(s_sel);  // hold = settings, here at this heater
            } else if (ev == Ev::Back) {
                s_screen = Screen::All;
                s_field = 0;
                s_editing = false;
            }
            break;
        case Screen::All:  // main screen: turn = setpoint, push = start / stop
            if (ev == Ev::Rotate) {
                if (!s_sp_pending) s_edit_sp = plate_setpoint();
                const int step = std::abs(detents) >= 3 ? 10 : 1;  // fast turn: 10 C steps
                float mx = 0;
                {
                    Guard g;
                    for (auto& cc : g_cfg.ch)
                        if (cc.enabled) mx = std::fmax(mx, cc.max_c);
                }
                if (mx <= 0) mx = 350;
                s_edit_sp = std::fmax(0.0f, std::fmin(s_edit_sp + detents * step, mx));
                s_sp_pending = true;
                s_sp_turn_ms = now_ms();
            } else if (ev == Ev::Push) {
                if (s_sp_pending) {  // pushing right after turning: take the new value now
                    set_all_setpoint(s_edit_sp);
                    s_sp_pending = false;
                }
                if (plate_heating()) {
                    set_all_mode(Mode::Off);
                } else if (set_all_mode(Mode::Auto) == 0) {
                    post_alarm(-1, "CANNOT HEAT", "No heater enabled,", "or STOP / service");
                }
            } else if (ev == Ev::Back) {
                s_screen = Screen::Home;  // per-heater list
            } else if (ev == Ev::Confirm) {
                open_diag(false);
            } else if (ev == Ev::PushLong) {
                s_menu.open();  // settings
            }
            break;
        case Screen::ServiceEnter:
            if (ev == Ev::Confirm) {
                enter_service();
                s_svc_sel = s_sel;
                s_screen = Screen::Service;
            } else if (ev == Ev::Back) {
                s_screen = Screen::Home;
            }
            break;
        case Screen::Service:
            if (ev == Ev::Rotate) {
                s_svc_sel = ((s_svc_sel + detents) % kN + kN) % kN;
            } else if (ev == Ev::Push || ev == Ev::Confirm) {
                if (!service_toggle(s_svc_sel))
                    post_alarm(s_svc_sel, "REFUSED", "STOP or over max", "temperature");
            } else if (ev == Ev::Back) {
                exit_service();
                s_screen = Screen::Home;
            }
            break;
        case Screen::Channel:
            if (!s_editing) {
                if (ev == Ev::Rotate) {
                    const int fc = field_count(s_sel);
                    s_field = ((s_field + detents) % fc + fc) % fc;
                } else if (ev == Ev::Push) {
                    begin_edit();
                } else if (ev == Ev::Confirm) {
                    open_diag(false);
                } else if (ev == Ev::PushLong) {
                    s_menu.open_channel(s_sel);  // this heater's settings: type, max, cold junction
                } else if (ev == Ev::Back) {
                    s_screen = Screen::Home;
                }
            } else {
                if (ev == Ev::Rotate) {
                    // Acceleration: fast turning moves in steps of 10.
                    const int step = std::abs(detents) >= 3 ? 10 : 1;
                    if (s_field == 0) {
                        Guard g;
                        s_edit_sp = std::fmax(0.0f, std::fmin(s_edit_sp + detents * step,
                                                              g_cfg.ch[s_sel].max_c));
                    } else if (s_field == 1) {
                        int m = (static_cast<int>(s_edit_mode) + (detents > 0 ? 1 : 2)) % 3;
                        s_edit_mode = static_cast<Mode>(m);
                    } else {
                        s_edit_pct = std::max(0, std::min(100, s_edit_pct + detents * 5));
                    }
                } else if (ev == Ev::Push || ev == Ev::Confirm) {
                    store_edit();
                } else if (ev == Ev::Back) {
                    s_editing = false;
                }
            }
            break;
        case Screen::Confirm:
            if (ev == Ev::Confirm) {
                if (!set_mode(s_sel, s_edit_mode))
                    post_alarm(s_sel, "REFUSED", "Channel not fitted", "(menu: Channels)");
                s_screen = Screen::Channel;
            } else if (ev == Ev::Back) {
                s_screen = Screen::Channel;
            }
            break;
    }
}

// ------------------------------------------------------------------ drawing
static void build_views(gfx::SystemView& s, gfx::ChannelView ch[kN], bool blink) {
    Guard g;
    s.power_w = g_live.power_w;
    s.amps = g_live.amps;
    s.wifi = wifi_linked();
    s.bus_v = g_live.bus_v;
    s.budget_w = g_cfg.power.budget_w();
    s.uptime_s = now_ms() / 1000;
    s.blink = blink;
    for (int n = 0; n < kN; ++n) {
        const ChannelLive& c = g_live.ch[n];
        const ChannelCfg& cc = g_cfg.ch[n];
        gfx::ChannelView& v = ch[n];
        v.enabled = cc.enabled;
        v.temp_c = c.valid ? c.temp_c : NAN;
        v.fault = channel_fault(c);
        v.setpoint_c = cc.setpoint_c;
        v.mode = c.mode;
        v.relay_on = c.relay_on;
        v.queue_pos = c.queue_pos;
        v.power_w = c.power_w;
        v.cj_c = c.cj_src == core::CjSource::Internal ? NAN : c.cj_c;  // panel: "CJ int"
        v.cj_src = c.cj_src == core::CjSource::Probe ? 'p' : 'b';
        v.duty_pct = c.mode == Mode::Manual ? cc.manual_pct : static_cast<int>(c.duty_avg * 100 + 0.5f);
        v.service_on = c.service_on;
    }
}

// What the sensors and chips report, for the diagnostics pages.
static void build_diag(gfx::DiagView& v) {
    Guard g;
    v.nsensors = std::min(g_live.ow_count, 12);
    for (int i = 0; i < v.nsensors; ++i) {
        const OwSensor& o = g_live.ow[i];
        gfx::DiagSensor& d = v.s[i];
        core::sensor_id(o.rom, d.id, sizeof d.id);
        d.c = o.ok ? o.c : NAN;
        d.fails = o.fails;
        int users = 0, first = -1;
        for (int n = 0; n < kN; ++n)
            if (g_cfg.ch[n].cj_ref == o.rom) {
                if (first < 0) first = n;
                ++users;
            }
        if (o.rom == g_cfg.cj_top_rom)
            std::snprintf(d.role, sizeof d.role, "U7");
        else if (o.rom == g_cfg.cj_bottom_rom)
            std::snprintf(d.role, sizeof d.role, "U8");
        else if (users)
            std::snprintf(d.role, sizeof d.role, "c%d%s", first, users > 1 ? "+" : "");
        else
            std::snprintf(d.role, sizeof d.role, "-");
    }
    v.bus_v = g_live.bus_v;
    v.amps = g_live.amps;
    v.power_w = g_live.power_w;
    v.ina = g_live.ina_ok;
    v.max = g_live.tc_ok;
    v.pcf = g_live.pcf_ok;
    v.oled = g_live.display_ok;
    std::snprintf(v.addr, sizeof v.addr, "%s", wifi_address());
}

static void render(bool blink) {
    gfx::SystemView s;
    gfx::ChannelView ch[kN];
    build_views(s, ch, blink);
    bool stopped;
    {
        Guard g;
        stopped = g_live.stop;
    }
    if (s_diag || s_menu.active()) {
        if (s_diag) {
            gfx::DiagView v;
            build_diag(v);
            const int pages = gfx::diag_page_count(v);
            s_diag_page = std::max(0, std::min(s_diag_page, pages - 1));
            gfx::draw_diag(s_fb, v, s_diag_page);
        } else {
            s_menu.draw(s_fb, blink);
        }
        if (stopped) {  // STOP (BACK held, web, console) must show whatever is open
            s_fb.fill(0, gfx::Framebuffer::kH - 9, gfx::Framebuffer::kW, 9);
            s_fb.text(1, gfx::Framebuffer::kH - 8, "STOP: heaters off", gfx::font_small, false);
        }
    } else if (stopped) {
        gfx::draw_stop(s_fb);
    } else if (s_screen == Screen::All) {
        gfx::PlateView pv;
        {
            Guard g;
            float sum = 0;
            pv.max_c = -1e9f;
            for (int n = 0; n < kN; ++n) {
                const ChannelLive& c = g_live.ch[n];
                const bool fitted = g_cfg.ch[n].enabled;
                if (fitted) ++pv.enabled;
                if (fitted && c.mode != Mode::Off) pv.heating = true;
                if (c.valid && !std::isnan(c.temp_c)) {
                    pv.max_c = std::fmax(pv.max_c, c.temp_c);  // HOT: any probe, fitted or not
                    if (fitted) {
                        ++pv.valid;
                        sum += c.temp_c;
                    }
                }
            }
            if (pv.valid) pv.temp_c = sum / pv.valid;
            pv.power_w = g_live.power_w;
            pv.budget_w = g_cfg.power.budget_w();
            // Ambient = the board's U7/U8 (the cold-junction pair, in free air at the terminals).
            const float t = g_live.cj_top, b = g_live.cj_bottom;
            pv.ambient_c = std::isnan(t) ? b : std::isnan(b) ? t : (t + b) / 2;
        }
        pv.setpoint_c = s_sp_pending ? s_edit_sp : plate_setpoint();
        pv.setpoint_pending = s_sp_pending;
        pv.hot = pv.max_c >= 50.0f;
        pv.ready = pv.heating && pv.valid && std::fabs(pv.temp_c - pv.setpoint_c) <= 3.0f;
        pv.blink = blink;
        gfx::draw_plate(s_fb, pv);
    } else if (s_screen == Screen::Service) {
        gfx::draw_service(s_fb, s, ch, s_svc_sel);
    } else if (s_screen == Screen::Home || s_screen == Screen::ServiceEnter) {
        gfx::draw_home(s_fb, s, ch, s_sel);
        if (s_screen == Screen::ServiceEnter)
            gfx::draw_dialog(s_fb, "SERVICE MODE", "Switch heaters by", "hand. All go OFF.",
                             "CON=enter BACK=no");
    } else {
        gfx::ChannelView v = ch[s_sel];
        if (s_editing) {  // show the value being edited
            if (s_field == 0) v.setpoint_c = s_edit_sp;
            if (s_field == 1) v.mode = s_edit_mode;
            if (s_field == 2) v.duty_pct = s_edit_pct;
        }
        gfx::draw_channel(s_fb, s, v, s_sel, s_field, s_editing);
        if (s_screen == Screen::Confirm) {
            char l1[22];
            std::snprintf(l1, sizeof l1, "Heat TC%d (K%d)?", s_sel, s_sel + 1);
            gfx::draw_dialog(s_fb, "CONFIRM", l1, s_edit_mode == Mode::Auto ? "Mode AUTO" : "Mode MAN",
                             "CON=yes  BACK=no");
        }
    }
    if (s_alarm_shown) gfx::draw_alarm(s_fb, s_alarm.title, s_alarm.line1, s_alarm.line2);
    for (int p = 0; p < gfx::Framebuffer::kPages; ++p) g_oled.flush_page(p, s_fb.page(p));
}

// ------------------------------------------------------------------ task
static void task(void*) {
    esp_task_wdt_add(nullptr);
    gpio_config_t c = {};
    c.pin_bit_mask = 1ULL << board::kEncoderPush;
    c.mode = GPIO_MODE_INPUT;  // input-only pin, pull-up on the panel
    gpio_config(&c);
    gpio_config_t led = {};
    led.pin_bit_mask = 1ULL << board::kLedGpio;
    led.mode = GPIO_MODE_OUTPUT;
    gpio_config(&led);

    Button push, con, bak;
    uint32_t last_input = now_ms(), last_draw = 0, last_save = now_ms();
    bool dimmed = false, asleep = false;
    uint8_t contrast;
    uint32_t sleep_s;
    bool rotated;
    {
        Guard g;
        contrast = g_cfg.contrast;
        sleep_s = g_cfg.sleep_s;
        rotated = g_cfg.rotate;
        if (g_live.display_ok) g_oled.set_rotated(rotated);
    }
    TickType_t wake = xTaskGetTickCount();
    while (true) {
        esp_task_wdt_reset();
        const uint32_t now = now_ms();
        const bool blink = (now / 500) & 1;

        // Display settings can change from the menu, the web page or the console.
        {
            uint8_t c;
            bool rot;
            {
                Guard g;
                c = g_cfg.contrast;
                rot = g_cfg.rotate;
                sleep_s = g_cfg.sleep_s;
            }
            if (rot != rotated && g_live.display_ok) g_oled.set_rotated(rot);
            rotated = rot;
            if (c != contrast && g_live.display_ok && !dimmed && !asleep) g_oled.set_contrast(c);
            contrast = c;
        }

        // Inputs.
        const int det = g_enc.take_detents();
        uint8_t port = 0xFF;  // CON/BAK read as released when the PCF8574A is missing
        if (g_live.pcf_ok) g_pcf.read(&port);
        Ev evs[4] = {Ev::None, Ev::None, Ev::None, Ev::None};
        evs[0] = det ? Ev::Rotate : Ev::None;
        evs[1] = push.feed(gpio_get_level(static_cast<gpio_num_t>(board::kEncoderPush)) == 0, now,
                           Ev::Push, Ev::PushLong, 800);
        evs[2] = con.feed(!(port & board::pcf::kConfirm), now, Ev::Confirm, Ev::None, 0);
        evs[3] = bak.feed(!(port & board::pcf::kBack), now, Ev::Back, Ev::BackLong, 2000);

        bool any = false;
        for (Ev e : evs) {
            if (e == Ev::None) continue;
            any = true;
            if (e == Ev::BackLong) {  // STOP works always, even with the display asleep
                request_stop();
                continue;
            }
            if (asleep || dimmed) continue;  // first input only wakes the display
            handle(e, det);
        }

        // Main-screen setpoint: store 1.5 s after the last turn (not on every detent).
        if (s_sp_pending && now - s_sp_turn_ms > 1500) {
            set_all_setpoint(s_edit_sp);
            s_sp_pending = false;
        }

        // Alarm popup: the oldest unacknowledged alarm. Closes when it is acknowledged
        // anywhere (web, console); the next one then takes its place.
        {
            Alarm a;
            const bool have = oldest_alarm(&a);
            if (have && (!s_alarm_shown || a.id != s_alarm.id)) {
                s_alarm = a;
                s_alarm_shown = true;
                s_alarm_since = now_ms();
                any = true;  // wake for alarms
            } else if (!have && s_alarm_shown) {
                s_alarm_shown = false;
                any = true;
            }
        }

        bool in_service;
        {
            Guard g;
            in_service = g_live.service;
        }
        // Display care: dim after 60 s, off after sleep_s.
        if (any) {
            last_input = now;
            if (asleep && g_live.display_ok) g_oled.set_on(true);
            if ((asleep || dimmed) && g_live.display_ok) g_oled.set_contrast(contrast);
            asleep = dimmed = false;
        } else if (in_service) {
            last_input = now;  // service mode: display stays on and bright
        } else if (!dimmed && now - last_input > 60000) {
            dimmed = true;
            if (g_live.display_ok) g_oled.set_contrast(0);
        }
        if (!asleep && sleep_s && now - last_input > sleep_s * 1000) {
            asleep = true;
            if (g_live.display_ok) g_oled.set_on(false);
        }

        if (g_live.display_ok && !asleep && (any || now - last_draw >= 250)) {
            render(blink);
            last_draw = now;
        }

        // LED: slow heartbeat, fast with unacknowledged alarms.
        int alarms;
        bool dirty;
        {
            Guard g;
            alarms = alarm_count();
            dirty = g_live.learned_dirty;
        }
        gpio_set_level(static_cast<gpio_num_t>(board::kLedGpio),
                       alarms ? ((now / 125) & 1) : ((now % 2000) < 50));

        // Learned heater powers: persist at most every 10 minutes.
        if (dirty && now - last_save > 600000) {
            settings_save();
            last_save = now;
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
    }
}

void start_ui_task() {
    xTaskCreatePinnedToCore(task, "ui", 6144, nullptr, 4, nullptr, 1);
    ESP_LOGI(TAG, "started");
}

}  // namespace app
