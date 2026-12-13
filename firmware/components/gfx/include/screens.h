// Front-panel screens (design: firmware/UI.md). Pure drawing from a view model:
// no hardware, no globals, so the host renders the same pixels for review.
#pragma once

#include <cmath>
#include <cstdint>

#include "framebuffer.h"

namespace gfx {

enum class Mode : uint8_t { Off, Auto, Manual };

struct ChannelView {
    bool enabled = false;
    float temp_c = 0;            // NaN = no reading
    const char* fault = nullptr; // "OPEN", ... or nullptr
    float setpoint_c = 0;
    Mode mode = Mode::Off;
    bool relay_on = false;
    int queue_pos = 0;           // >0: waiting for the power budget
    float power_w = 0;           // this heater's present power
    float cj_c = 0;              // cold-junction temperature used (NaN = internal)
    char cj_src = 'b';           // where it comes from: 'b' U7/U8, 'p' a probe
    int duty_pct = 0;
    bool service_on = false;     // service mode: switched on by hand (may still be queued)
};

struct SystemView {
    float power_w = 0;
    float amps = 0;
    float bus_v = 0;
    float budget_w = 440;
    bool wifi = false;
    bool clock_valid = false;
    int hh = 0, mm = 0;
    uint32_t uptime_s = 0;
    bool blink = false;          // toggles at 1 Hz
};

void draw_status_bar(Framebuffer& fb, const SystemView& s);
void draw_home(Framebuffer& fb, const SystemView& s, const ChannelView ch[8], int selected);
void draw_channel(Framebuffer& fb, const SystemView& s, const ChannelView& c, int n, int field,
                  bool editing);
struct GroupView {
    int enabled = 0;      // channels enabled
    int valid = 0;        // with a good reading
    int heating = 0;      // relays on now
    float avg_c = 0, min_c = 0, max_c = 0;
    float setpoint_c = 0; // common setpoint (NaN = channels differ)
    const char* mode = "OFF";  // "OFF", "AUTO", "MIXED"
};
struct PlateView {
    int enabled = 0;           // heaters fitted
    int valid = 0;             // probes with a reading
    float temp_c = 0;          // average of the fitted probes
    float ambient_c = NAN;     // the board's U7/U8: the bar starts here; NaN hides the bar
    float max_c = 0;           // hottest probe (for HOT)
    float setpoint_c = 0;
    bool setpoint_pending = false;  // being turned, not stored yet
    bool heating = false;      // switched on
    bool ready = false;        // heating and within +-3 C of the setpoint
    bool hot = false;          // surface above 50 C
    float power_w = 0;
    float budget_w = 0;        // power the heaters may draw together: the power bar's full
    bool blink = false;
};
// Temperature bar: 0 at ambient, 1 at the setpoint (clamped); NaN = hide it.
float plate_progress(const PlateView& p);
// Power bar: power over budget (clamped); NaN = hide it.
float power_fraction(const PlateView& p);
// Main screen (all heaters): turn = setpoint, push = start / stop.
void draw_plate(Framebuffer& fb, const PlateView& p);

// All heaters together: one setpoint and one mode for the whole object.
void draw_all(Framebuffer& fb, const SystemView& s, const GroupView& g, int field, bool editing);

void draw_stop(Framebuffer& fb);
// Service mode: every heater's temperature and state, total current.
void draw_service(Framebuffer& fb, const SystemView& s, const ChannelView ch[8], int selected);
void draw_alarm(Framebuffer& fb, const char* title, const char* line1, const char* line2);

// Diagnostics (menu > Diagnostics): read-only pages of what the sensors and chips report.
struct DiagSensor {
    char id[8];        // 6-digit short id
    float c;           // NaN: no reading
    char role[4];      // "U7", "U8", "c4" (probe for TC4), "c4+" (several), "-"
    uint32_t fails;    // failed reads since boot
};
struct DiagView {
    int nsensors = 0;
    DiagSensor s[12] = {};
    float bus_v = NAN, amps = NAN, power_w = NAN;
    bool ina = false, max = false, pcf = false, oled = false;
    char addr[24] = "";  // IP address or why there is none
};
// Word wrap: s into lines of at most `width` characters (width <= 21), breaking at spaces;
// a word longer than a line is cut. Returns the number of lines (at most max_lines).
int wrap(const char* s, int width, char lines[][22], int max_lines);

int diag_page_count(const DiagView& v);
// Page p's title and lines (at most 7, each at most 21 characters); returns the count.
int diag_page(const DiagView& v, int p, char title[24], char lines[7][24]);
void draw_diag(Framebuffer& fb, const DiagView& v, int page);
void draw_dialog(Framebuffer& fb, const char* title, const char* line1, const char* line2,
                 const char* footer);

}  // namespace gfx
