#include "screens.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace gfx {

namespace {
constexpr int kCell = 6;  // small font cell width

void text_right(Framebuffer& fb, int x_right, int y, const char* s, const Font& f = font_small) {
    fb.text(x_right - Framebuffer::text_width(s, f), y, s, f);
}

void text_center(Framebuffer& fb, int y, const char* s, const Font& f = font_small) {
    fb.text((Framebuffer::kW - Framebuffer::text_width(s, f)) / 2, y, s, f);
}

const char* mode_text(Mode m) {
    switch (m) {
        case Mode::Auto: return "AUTO";
        case Mode::Manual: return "MAN";
        default: return "OFF";
    }
}

// Heater marker in one small-font cell: filled block = relay on, '+' = waiting.
void marker(Framebuffer& fb, int x, int y, const ChannelView& c) {
    if (c.relay_on)
        fb.fill(x + 1, y + 1, 4, 6);
    else if (c.queue_pos > 0)
        fb.text(x, y, "+");
}
}  // namespace

void draw_status_bar(Framebuffer& fb, const SystemView& s) {
    char buf[32];
    if (s.clock_valid)
        std::snprintf(buf, sizeof buf, "%02d:%02d", s.hh, s.mm);
    else  // uptime h:mm until the clock is known
        std::snprintf(buf, sizeof buf, "%2u:%02u", unsigned(s.uptime_s / 3600 % 100),
                      unsigned(s.uptime_s / 60 % 60));
    fb.text(0, 0, buf);
    std::snprintf(buf, sizeof buf, "%3.0fW", s.power_w);
    fb.text(6 * kCell, 0, buf);
    if (s.power_w > 0.9f * s.budget_w) fb.invert(6 * kCell - 1, 0, 4 * kCell + 1, 8);
    std::snprintf(buf, sizeof buf, "%4.1fV", s.bus_v);
    fb.text(11 * kCell, 0, buf);
    if (s.wifi) fb.text(17 * kCell, 0, "W");
    fb.hline(0, 9, Framebuffer::kW);
}

void draw_home(Framebuffer& fb, const SystemView& s, const ChannelView ch[8], int selected) {
    fb.clear();
    draw_status_bar(fb, s);
    fb.vline(63, 11, 53);
    for (int n = 0; n < 8; ++n) {
        const ChannelView& c = ch[n];
        const int col = n / 4, row = n % 4;
        const int x = col * 65 + 1, y = 12 + row * 13;
        char buf[16];
        std::snprintf(buf, sizeof buf, "%d", n);
        fb.text(x, y, buf);
        // Temperature or state, right-aligned in 4 cells.
        if (!c.enabled)
            std::snprintf(buf, sizeof buf, "---");
        else if (c.fault)
            std::snprintf(buf, sizeof buf, "%.4s", c.fault);
        else if (std::isnan(c.temp_c))
            std::snprintf(buf, sizeof buf, "?");
        else
            std::snprintf(buf, sizeof buf, "%d", static_cast<int>(std::lround(c.temp_c)));
        text_right(fb, x + 6 * kCell, y, buf);
        marker(fb, x + 6 * kCell, y, c);
        if (c.enabled) {
            if (c.mode == Mode::Off)
                std::snprintf(buf, sizeof buf, "OFF");
            else if (c.mode == Mode::Manual)
                std::snprintf(buf, sizeof buf, "%d%%", c.duty_pct);
            else
                std::snprintf(buf, sizeof buf, "%d", static_cast<int>(std::lround(c.setpoint_c)));
            text_right(fb, x + 10 * kCell + 1, y, buf);
        }
        if (n == selected) fb.invert(x - 1, y - 2, 62, 12);
    }
}

void draw_channel(Framebuffer& fb, const SystemView& s, const ChannelView& c, int n, int field,
                  bool editing) {
    fb.clear();
    char buf[32];
    std::snprintf(buf, sizeof buf, "TC%d  K%d", n, n + 1);
    fb.text(0, 0, buf);
    const char* m = c.enabled ? mode_text(c.mode) : "DISABLED";
    text_right(fb, Framebuffer::kW, 0, m);
    if (field == 1) {
        const int w = Framebuffer::text_width(m);
        fb.invert(Framebuffer::kW - w - 1, 0, w + 1, 8);
        if (editing && s.blink) fb.rect(Framebuffer::kW - w - 2, 0, w + 2, 8, false);
    }
    fb.hline(0, 9, Framebuffer::kW);

    // Big temperature, or the fault text.
    if (c.fault) {
        const int w = Framebuffer::text_width(c.fault);
        fb.fill(64 - w / 2 - 4, 16, w + 8, 14);
        fb.text(64 - w / 2, 19, c.fault, font_small, false);
    } else if (!c.enabled || std::isnan(c.temp_c)) {
        text_center(fb, 14, "---", font_big);
    } else {
        std::snprintf(buf, sizeof buf, "%.1f\x7f" "C", c.temp_c);
        text_center(fb, 13, buf, font_big);
    }

    // Setpoint (field 0), output, relay.
    std::snprintf(buf, sizeof buf, "Set %3d\x7f", static_cast<int>(std::lround(c.setpoint_c)));
    fb.text(0, 38, buf);
    if (field == 0) {
        fb.invert(4 * kCell - 1, 37, 4 * kCell + 1, 9);
        if (editing && s.blink) fb.rect(4 * kCell - 2, 36, 4 * kCell + 3, 11);
    }
    std::snprintf(buf, sizeof buf, "Out %3d%%", c.duty_pct);
    fb.text(10 * kCell, 38, buf);
    marker(fb, 19 * kCell, 38, c);

    if (c.queue_pos > 0) {
        std::snprintf(buf, sizeof buf, "waiting: #%d in queue", c.queue_pos);
        fb.text(0, 56, buf);
    } else if (!editing) {
        // The link to the rest of this heater's settings (type, max, cold junction).
        text_center(fb, 56, "CON:diag hold:menu");
    }
    if (std::isnan(c.cj_c))
        std::snprintf(buf, sizeof buf, "P %3.0fW  CJ int", c.power_w);
    else
        std::snprintf(buf, sizeof buf, "P %3.0fW  CJ %4.1f%c", c.power_w, c.cj_c, c.cj_src);
    fb.text(0, 47, buf);
}

void draw_service(Framebuffer& fb, const SystemView& s, const ChannelView ch[8], int selected) {
    fb.clear();
    char buf[32];
    fb.fill(0, 0, 42, 9);
    fb.text(1, 1, "SERVICE", font_small, false);
    std::snprintf(buf, sizeof buf, "%5.2fA", s.amps);
    fb.text(46, 1, buf);
    std::snprintf(buf, sizeof buf, "%4.1fV", s.bus_v);
    text_right(fb, Framebuffer::kW, 1, buf);
    fb.hline(0, 10, Framebuffer::kW);
    fb.vline(63, 12, 52);
    for (int n = 0; n < 8; ++n) {
        const ChannelView& c = ch[n];
        const int x = (n / 4) * 65 + 1, y = 13 + (n % 4) * 13;
        std::snprintf(buf, sizeof buf, "K%d", n + 1);
        fb.text(x, y, buf);
        if (c.fault)
            std::snprintf(buf, sizeof buf, "%.4s", c.fault);
        else if (std::isnan(c.temp_c))
            std::snprintf(buf, sizeof buf, "---");
        else
            std::snprintf(buf, sizeof buf, "%d", static_cast<int>(std::lround(c.temp_c)));
        text_right(fb, x + 7 * kCell, y, buf);
        // ON = relay closed, Qn = switched on, n-th in the power queue, -- = off
        if (c.relay_on)
            std::snprintf(buf, sizeof buf, "ON");
        else if (c.service_on && c.queue_pos > 0)
            std::snprintf(buf, sizeof buf, "Q%d", c.queue_pos > 9 ? 9 : c.queue_pos);
        else if (c.service_on)
            std::snprintf(buf, sizeof buf, "..");
        else
            std::snprintf(buf, sizeof buf, "--");
        fb.text(x + 8 * kCell, y, buf);
        if (n == selected) fb.invert(x - 1, y - 2, 62, 12);
    }
}

static float clamp01(float f) { return f < 0 ? 0 : f > 1 ? 1 : f; }

float plate_progress(const PlateView& p) {
    if (p.valid == 0 || std::isnan(p.ambient_c) || std::isnan(p.temp_c)) return NAN;
    const float span = p.setpoint_c - p.ambient_c;
    if (span <= 0) return p.temp_c >= p.setpoint_c ? 1.0f : 0.0f;
    return clamp01((p.temp_c - p.ambient_c) / span);
}

float power_fraction(const PlateView& p) {
    if (!(p.budget_w > 0) || std::isnan(p.power_w)) return NAN;
    return clamp01(p.power_w / p.budget_w);
}

void draw_plate(Framebuffer& fb, const PlateView& p) {
    fb.clear();
    char buf[32];
    // Status line: state on the left (inverted when it matters), power on the right.
    const char* st = p.heating ? (p.ready ? "READY" : "HEATING") : (p.hot ? "HOT" : "OFF");
    const int w = Framebuffer::text_width(st);
    if (p.heating || (p.hot && p.blink)) {
        fb.fill(0, 0, w + 4, 9);
        fb.text(2, 1, st, font_small, false);
    } else {
        fb.text(2, 1, st);
    }
    // Power: a small bar of power over the budget at the right edge (fixed, so it does not
    // move as the digits change), the watts right-aligned just left of it.
    std::snprintf(buf, sizeof buf, "%.0fW", p.power_w);
    const float pf = power_fraction(p);
    if (std::isnan(pf)) {
        text_right(fb, Framebuffer::kW, 1, buf);
    } else {
        constexpr int bw = 30;
        const int bx = Framebuffer::kW - bw;
        fb.rect(bx, 2, bw, 5);
        fb.fill(bx + 1, 3, static_cast<int>((bw - 2) * pf + 0.5f), 3);
        text_right(fb, bx - 3, 1, buf);
    }
    fb.hline(0, 10, Framebuffer::kW);

    if (p.enabled == 0) {
        text_center(fb, 18, "no heaters enabled");
        text_center(fb, 30, "web page: tick Fitted");
        return;
    }
    if (p.valid == 0)
        std::snprintf(buf, sizeof buf, "---");
    else
        std::snprintf(buf, sizeof buf, "%d\x7f" "C", static_cast<int>(std::lround(p.temp_c)));
    text_center(fb, 13, buf, font_big);

    std::snprintf(buf, sizeof buf, "SET %d\x7f" "C", static_cast<int>(std::lround(p.setpoint_c)));
    const int sw = Framebuffer::text_width(buf);
    const int sx = (Framebuffer::kW - sw) / 2;
    fb.text(sx, 37, buf);
    if (p.setpoint_pending) fb.invert(sx - 2, 36, sw + 3, 9);

    // Temperature from ambient (U7/U8) to the setpoint; no bar without ambient.
    const float f = plate_progress(p);
    if (!std::isnan(f)) {
        fb.rect(4, 47, 120, 6);
        fb.fill(5, 48, static_cast<int>(118 * f), 4);
    }
    // "hold" = keep the knob pressed (0.8 s): the settings menu.
    text_center(fb, 56, p.heating ? "push:stop  hold:menu" : "push:start hold:menu");
}

void draw_all(Framebuffer& fb, const SystemView& s, const GroupView& g, int field, bool editing) {
    fb.clear();
    char buf[32];
    fb.text(0, 0, "ALL HEATERS");
    text_right(fb, Framebuffer::kW, 0, g.mode);
    if (field == 1) {
        const int w = Framebuffer::text_width(g.mode);
        fb.invert(Framebuffer::kW - w - 1, 0, w + 1, 8);
        if (editing && s.blink) fb.rect(Framebuffer::kW - w - 2, 0, w + 2, 8, false);
    }
    fb.hline(0, 9, Framebuffer::kW);
    if (g.valid == 0) {
        text_center(fb, 14, "---", font_big);
    } else {
        std::snprintf(buf, sizeof buf, "%.1f\x7f" "C", g.avg_c);  // average of all probes
        text_center(fb, 13, buf, font_big);
    }
    if (std::isnan(g.setpoint_c))
        std::snprintf(buf, sizeof buf, "Set ---");
    else
        std::snprintf(buf, sizeof buf, "Set %3d\x7f", static_cast<int>(std::lround(g.setpoint_c)));
    fb.text(0, 38, buf);
    if (field == 0) {
        fb.invert(4 * kCell - 1, 37, 4 * kCell + 1, 9);
        if (editing && s.blink) fb.rect(4 * kCell - 2, 36, 4 * kCell + 3, 11);
    }
    if (g.valid) {
        std::snprintf(buf, sizeof buf, "%d..%d", static_cast<int>(std::lround(g.min_c)),
                      static_cast<int>(std::lround(g.max_c)));
        text_right(fb, Framebuffer::kW, 38, buf);
    }
    std::snprintf(buf, sizeof buf, "P %3.0fW  on %d/%d", s.power_w, g.heating, g.enabled);
    fb.text(0, 47, buf);
    if (g.enabled == 0)
        fb.text(0, 56, "no channel enabled");
    else
        fb.text(0, 56, "BACK:list CON:diag");
}

void draw_stop(Framebuffer& fb) {
    fb.clear();
    fb.rect(0, 0, Framebuffer::kW, Framebuffer::kH);
    fb.rect(2, 2, Framebuffer::kW - 4, Framebuffer::kH - 4);
    fb.fill(6, 10, Framebuffer::kW - 12, 26);
    const char* l1 = "ALL HEATERS";
    const char* l2 = "OFF";
    fb.text((Framebuffer::kW - Framebuffer::text_width(l1)) / 2, 13, l1, font_small, false);
    fb.text((Framebuffer::kW - Framebuffer::text_width(l2)) / 2, 24, l2, font_small, false);
    text_center(fb, 46, "CON = resume");
}

void draw_dialog(Framebuffer& fb, const char* title, const char* line1, const char* line2,
                 const char* footer) {
    fb.fill(4, 6, 120, 52, false);
    fb.rect(4, 6, 120, 52);
    fb.fill(5, 7, 118, 10);
    fb.text(8, 8, title, font_small, false);
    fb.text(8, 21, line1);
    fb.text(8, 31, line2);
    fb.text(8, 46, footer);
}

void draw_alarm(Framebuffer& fb, const char* title, const char* line1, const char* line2) {
    draw_dialog(fb, title, line1, line2, "any key: OK");
}

// ------------------------------------------------------------------ diagnostics
namespace {
constexpr int kDiagRows = 7;

// A line, cut to the 23 characters the line buffers hold (the panel shows 21).
void line(char* out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void line(char* out, const char* fmt, ...) {
    char b[64];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    size_t k = 0;
    for (; b[k] && k < 23; ++k) out[k] = b[k];
    out[k] = 0;
}

int pages_of(int n) { return n <= 0 ? 1 : (n + kDiagRows - 1) / kDiagRows; }

void temp5(char* b, size_t n, float c) {
    if (std::isnan(c))
        std::snprintf(b, n, "   --");
    else if (std::fabs(c) >= 999.5f)
        std::snprintf(b, n, "%5.0f", c);
    else
        std::snprintf(b, n, "%5.1f", c);
}

}  // namespace

int wrap(const char* s, int width, char lines[][22], int max_lines) {
    if (width > 21) width = 21;
    int n = 0;
    while (*s && n < max_lines) {
        while (*s == ' ') ++s;
        if (!*s) break;
        int len = static_cast<int>(std::strlen(s));
        int take = len;
        if (len > width) {
            take = width;
            while (take > 0 && s[take] != ' ') --take;  // the last space that fits
            if (take == 0) take = width;                  // one word longer than a line
        }
        int k = take;
        while (k > 0 && s[k - 1] == ' ') --k;
        std::memcpy(lines[n], s, k);
        lines[n++][k] = 0;
        s += take;
    }
    return n;
}

int diag_page_count(const DiagView& v) { return pages_of(v.nsensors) + 1; }

int diag_page(const DiagView& v, int p, char title[24], char lines[7][24]) {
    const int ps = pages_of(v.nsensors);
    int n = 0;
    if (p < ps) {
        line(title, "1-Wire: %d found", v.nsensors);
        for (int i = p * kDiagRows; i < v.nsensors && n < kDiagRows; ++i, ++n) {
            const DiagSensor& s = v.s[i];
            char t[8], st[8];
            temp5(t, sizeof t, s.c);
            if (s.fails)
                std::snprintf(st, sizeof st, "e%u", static_cast<unsigned>(s.fails > 999 ? 999 : s.fails));
            else
                std::snprintf(st, sizeof st, "ok");
            line(lines[n], "%-6.6s %s %-3.3s %s", s.id, t, s.role, st);
        }
        if (!v.nsensors) line(lines[n++], "no DS18B20 found");
        return n;
    }
    line(title, "Power & chips");
    line(lines[n++], "%4.1fV %5.2fA %4.0fW", v.bus_v, v.amps, v.power_w);
    line(lines[n++], "INA226 %-4s MAX %s", v.ina ? "ok" : "NO", v.max ? "ok" : "NO");
    line(lines[n++], "PCF    %-4s OLED %s", v.pcf ? "ok" : "NO", v.oled ? "ok" : "NO");
    line(lines[n++], "IP %.18s", v.addr);
    return n;
}

void draw_diag(Framebuffer& fb, const DiagView& v, int page) {
    fb.clear();
    const int pages = diag_page_count(v);
    page = page < 0 ? 0 : page >= pages ? pages - 1 : page;
    char title[24], lines[7][24], pg[24];
    const int n = diag_page(v, page, title, lines);
    fb.text(1, 0, title);
    std::snprintf(pg, sizeof pg, "%d/%d", page + 1, pages);
    text_right(fb, Framebuffer::kW, 0, pg);
    fb.invert(0, 0, Framebuffer::kW, 8);
    for (int i = 0; i < n; ++i) fb.text(0, 8 * (i + 1), lines[i]);
}

}  // namespace gfx
