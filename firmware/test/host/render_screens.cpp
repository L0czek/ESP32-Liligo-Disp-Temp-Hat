// Renders the front-panel screens to PBM files for review (no hardware needed):
//   ./build-host/render_screens <outdir>
// Convert/scale with: python3 tools/pbm_to_png.py <outdir>
#include <cmath>
#include <cstdio>
#include <string>

#include "menu.h"
#include "screens.h"

using namespace gfx;

namespace {
// Settings for the menu frames: this unit's U7/U8 and one probe on the bus.
struct DemoHost : MenuHost {
    core::Settings cfg;
    core::Env env;
    core::SensorSeen seen[3] = {{0xa7000011755a0328ULL, 25.1f}, {0xbf00001175544928ULL, 23.4f},
                                {0x1200001199887728ULL, 22.8f}};
    DemoHost() {
        env.cfg = &cfg;
        env.sensors = seen;
        env.nsensors = 3;
        env.ssid = "hat-C6C9";
        env.clients = 1;
        std::snprintf(env.wifi_pass, sizeof env.wifi_pass, "84k5r2whvt");
        cfg.cj_top_rom = seen[0].rom;
        cfg.cj_bottom_rom = seen[1].rom;
        cfg.ch[0].enabled = cfg.ch[2].enabled = true;
        cfg.ch[2].setpoint_c = 180;
        cfg.learned_cold_w[2] = 96;
        cfg.learned_hot_w[2] = 47;
    }
    void read(const std::function<void(const core::Env&)>& f) override { f(env); }
    core::Result change(const std::function<core::Result(core::Env&)>& f) override { return f(env); }
    void reset_learned() override {}
    bool calibrate_current(float, char*, size_t) override { return true; }
    bool can_enter_service(char*, size_t) override { return true; }
};
}  // namespace

static void save(const Framebuffer& fb, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P1\n%d %d\n", Framebuffer::kW, Framebuffer::kH);
    for (int y = 0; y < Framebuffer::kH; ++y) {
        for (int x = 0; x < Framebuffer::kW; ++x) std::fputs(fb.get(x, y) ? "1 " : "0 ", f);
        std::fputc('\n', f);
    }
    std::fclose(f);
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : ".";
    SystemView s;
    s.power_w = 178;
    s.bus_v = 24.1f;
    s.wifi = true;
    s.blink = true;
    s.clock_valid = true;
    s.hh = 14;
    s.mm = 2;
    ChannelView ch[8];
    const float temps[8] = {182, 65, 0, 178, 0, 21, 250, 249.6f};
    for (int n = 0; n < 8; ++n) {
        ch[n].enabled = true;
        ch[n].temp_c = temps[n];
        ch[n].setpoint_c = 180;
        ch[n].mode = Mode::Auto;
        ch[n].cj_c = 31.2f;
        ch[n].power_w = 48;
    }
    ch[0].relay_on = true;
    ch[0].duty_pct = 35;
    ch[1].queue_pos = 1;
    ch[1].setpoint_c = 70;
    ch[2].fault = "OPEN";
    ch[3].relay_on = true;
    ch[4].enabled = false;
    ch[5].mode = Mode::Off;
    ch[6].mode = Mode::Manual;
    ch[6].duty_pct = 20;
    ch[7].setpoint_c = 250;

    Framebuffer fb;
    draw_home(fb, s, ch, 0);
    save(fb, dir + "/home.pbm");
    draw_channel(fb, s, ch[0], 0, 0, false);
    save(fb, dir + "/channel.pbm");
    ch[1].temp_c = 65.4f;
    draw_channel(fb, s, ch[1], 1, 1, false);
    save(fb, dir + "/channel_waiting.pbm");
    draw_channel(fb, s, ch[2], 2, 0, false);
    save(fb, dir + "/channel_fault.pbm");
    draw_stop(fb);
    save(fb, dir + "/stop.pbm");
    draw_home(fb, s, ch, 2);
    draw_alarm(fb, "ALARM  TC2", "Thermocouple OPEN", "Heater K3 is OFF");
    save(fb, dir + "/alarm.pbm");
    {
        gfx::DiagView v;
        v.nsensors = 3;
        v.s[0] = {"755449", 22.31f, "U8", 0};
        v.s[1] = {"755a03", 23.25f, "U7", 0};
        v.s[2] = {"998877", 24.1f, "c5", 3};
        v.bus_v = 24.1f; v.amps = 2.0f; v.power_w = 48.2f;
        v.ina = v.max = v.pcf = v.oled = true;
        std::snprintf(v.addr, sizeof v.addr, "10.8.0.104");
        for (int p = 0; p < 2; ++p) {
            gfx::draw_diag(fb, v, p);
            save(fb, dir + "/diag" + std::to_string(p + 1) + ".pbm");
        }
    }
    s.amps = 6.84f;
    s.power_w = 164;
    for (int n = 0; n < 8; ++n) ch[n].service_on = false;
    ch[0].service_on = true;   // on, relay closed
    ch[3].service_on = true;
    ch[1].service_on = true;   // on, waiting for the budget
    ch[4].temp_c = 23.4f;
    ch[4].enabled = true;
    draw_service(fb, s, ch, 1);
    save(fb, dir + "/service.pbm");
    draw_home(fb, s, ch, 0);
    draw_dialog(fb, "SERVICE MODE", "Switch heaters by", "hand. All go OFF.", "CON=enter BACK=no");
    save(fb, dir + "/service_enter.pbm");
    GroupView gv;
    gv.enabled = 8; gv.valid = 7; gv.heating = 5;
    gv.avg_c = 181.6f; gv.min_c = 176; gv.max_c = 186; gv.setpoint_c = 180; gv.mode = "AUTO";
    s.power_w = 240;
    draw_all(fb, s, gv, 0, false);
    save(fb, dir + "/all.pbm");
    PlateView pv;
    pv.enabled = 8; pv.valid = 8; pv.temp_c = 151.3f; pv.max_c = 158; pv.setpoint_c = 180;
    pv.heating = true; pv.power_w = 312; pv.hot = true; pv.ambient_c = 23; pv.budget_w = 440;
    draw_plate(fb, pv);
    save(fb, dir + "/plate_heating.pbm");
    pv.heating = false; pv.temp_c = 86; pv.power_w = 0; pv.blink = true; pv.setpoint_pending = true;
    pv.setpoint_c = 200;
    draw_plate(fb, pv);
    save(fb, dir + "/plate_hot_off.pbm");
    DemoHost h;
    Menu m(h);
    m.open();
    m.draw(fb, true);
    save(fb, dir + "/menu_top.pbm");
    m.event(Ev::Rotate, 2);  // past Heater list and Diagnostics
    m.event(Ev::Push, 0);    // Channels
    m.event(Ev::Rotate, 2);
    m.draw(fb, true);
    save(fb, dir + "/menu_channels.pbm");
    m.event(Ev::Push, 0);  // TC2
    m.event(Ev::Rotate, 3);
    m.draw(fb, true);
    save(fb, dir + "/menu_channel.pbm");
    m.event(Ev::PushLong, 0);  // Max temp: its description
    m.draw(fb, true);
    save(fb, dir + "/menu_help.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 4);    // Cold peak: long enough to scroll
    m.event(Ev::PushLong, 0);
    m.draw(fb, true);
    save(fb, dir + "/menu_help_long.pbm");
    m.event(Ev::Rotate, 5);
    m.draw(fb, true);
    save(fb, dir + "/menu_help_long_end.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, -4);
    m.event(Ev::Push, 0);  // edit Max temp
    m.event(Ev::Rotate, 1);
    m.draw(fb, true);
    save(fb, dir + "/menu_edit_number.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 3);  // Cold junct.
    m.event(Ev::Push, 0);
    m.event(Ev::Rotate, 2);
    m.draw(fb, true);
    save(fb, dir + "/menu_choice.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 2);
    m.draw(fb, true);
    save(fb, dir + "/menu_channel_end.pbm");
    m.event(Ev::Rotate, -7);  // Type: list scrolled to the bottom, then a choice list
    m.event(Ev::Push, 0);
    m.draw(fb, true);
    save(fb, dir + "/menu_choice_type.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 6);
    h.env.heating[2] = true;
    m.event(Ev::Rotate, -8);  // Fitted
    m.event(Ev::Push, 0);     // refused while heating
    m.draw(fb, true);
    save(fb, dir + "/menu_refused.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 1);   // Sensors
    m.event(Ev::Push, 0);
    m.draw(fb, true);
    save(fb, dir + "/menu_sensors.pbm");
    m.event(Ev::Back, 0);
    m.event(Ev::Rotate, 3);   // Network
    m.event(Ev::Push, 0);
    m.draw(fb, true);
    save(fb, dir + "/menu_network.pbm");
    m.event(Ev::Rotate, 1);
    std::snprintf(h.env.wifi_pass, sizeof h.env.wifi_pass, "a-much-longer-passphrase-set-from-the-web-page");
    m.event(Ev::Push, 0);     // password editor
    m.draw(fb, true);
    save(fb, dir + "/menu_password_now.pbm");
    for (const char* c = "abc"; *c; ++c) m.event(Ev::Push, 0), m.event(Ev::Rotate, 1);
    m.draw(fb, true);
    save(fb, dir + "/menu_password.pbm");
    std::printf("written to %s\n", dir.c_str());
    return 0;
}
