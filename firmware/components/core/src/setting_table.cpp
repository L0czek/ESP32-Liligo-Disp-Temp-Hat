#include "setting_table.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace core {
namespace {

enum class Special : uint8_t {
    None,
    TcType,     // choice: thermocouple letters
    CjChannel,  // choice: board, internal, a probe
    CjTop,      // choice: none, a sensor
    CjBottom,
    WifiPass,   // text
    Ssid,       // info text
};

struct Def {
    const char* name;   // channel settings: without the "chN." prefix
    const char* group;  // channel settings: nullptr ("Channels/TCn")
    const char* label;
    Kind kind;
    const char* unit;
    float min, max, step;
    uint8_t dec;
    bool reboot;
    Special sp;
    float (*get)(const Env&, int ch);
    void (*put)(Env&, int ch, float v);
    // Extra rule for a number: the refusal message, or nullptr.
    const char* (*check)(const Env&, int ch, float v);
    const char* zero_text;  // shown instead of 0 ("never")
};

constexpr char kTcLetters[] = "BEJKNRST";

#define G(expr) [](const Env& e, int ch) -> float { (void)ch; return static_cast<float>(expr); }
#define P(stmt) [](Env& e, int ch, float v) { (void)ch; stmt; }

const char* setpoint_check(const Env& e, int ch, float v) {
    return v > e.cfg->ch[ch].max_c ? "above max temp" : nullptr;
}

const Def kDefs[] = {
    // ---- per channel (keys chN.<name>)
    {"fitted", nullptr, "Fitted", Kind::Toggle, "", 0, 1, 1, 0, false, Special::None,
     G(e.cfg->ch[ch].enabled), P(e.cfg->ch[ch].enabled = v != 0), nullptr, nullptr},
    {"tc_type", nullptr, "Type", Kind::Choice, "", 0, 7, 1, 0, false, Special::TcType,
     G(e.cfg->ch[ch].tc_type), P(e.cfg->ch[ch].tc_type = static_cast<uint8_t>(v)), nullptr, nullptr},
    {"setpoint", nullptr, "Setpoint", Kind::Number, "C", 0, 1800, 1, 0, false, Special::None,
     G(e.cfg->ch[ch].setpoint_c), P(e.cfg->ch[ch].setpoint_c = v), setpoint_check, nullptr},
    {"max", nullptr, "Max temp", Kind::Number, "C", 0, 1800, 1, 0, false, Special::None,
     G(e.cfg->ch[ch].max_c),
     P(e.cfg->ch[ch].max_c = v; if (e.cfg->ch[ch].setpoint_c > v) e.cfg->ch[ch].setpoint_c = v),
     nullptr, nullptr},
    {"hyst", nullptr, "Hysteresis", Kind::Number, "C", 0, 100, 0.5f, 1, false, Special::None,
     G(e.cfg->ch[ch].hyst_c), P(e.cfg->ch[ch].hyst_c = v), nullptr, nullptr},
    {"manual", nullptr, "Manual duty", Kind::Number, "%", 0, 100, 5, 0, false, Special::None,
     G(e.cfg->ch[ch].manual_pct), P(e.cfg->ch[ch].manual_pct = static_cast<uint8_t>(std::lround(v))),
     nullptr, nullptr},
    {"cj", nullptr, "Cold junct.", Kind::Choice, "", 0, 0, 1, 0, false, Special::CjChannel,
     nullptr, nullptr, nullptr, nullptr},
    {"cold_w", nullptr, "Cold peak", Kind::Info, "W", 0, 0, 0, 0, false, Special::None,
     G(e.cfg->learned_cold_w[ch]), nullptr, nullptr, nullptr},
    {"hot_w", nullptr, "Hot power", Kind::Info, "W", 0, 0, 0, 0, false, Special::None,
     G(e.cfg->learned_hot_w[ch]), nullptr, nullptr, nullptr},
    // ---- Sensors
    {"cj.top", "Sensors", "U7 (top)", Kind::Choice, "", 0, 0, 1, 0, false, Special::CjTop,
     nullptr, nullptr, nullptr, nullptr},
    {"cj.bottom", "Sensors", "U8 (bottom)", Kind::Choice, "", 0, 0, 1, 0, false, Special::CjBottom,
     nullptr, nullptr, nullptr, nullptr},
    {"ina.gain", "Sensors", "Current gain", Kind::Number, "", 0, 10, 0.001f, 4, false, Special::None,
     G(e.cfg->ina_gain), P(e.cfg->ina_gain = v), nullptr, nullptr},
    // ---- Power
    {"power.supply", "Power", "Supply", Kind::Number, "W", 0, 5000, 10, 0, false, Special::None,
     G(e.cfg->power.supply_w), P(e.cfg->power.supply_w = v), nullptr, nullptr},
    {"power.fraction", "Power", "Usable", Kind::Number, "", 0, 1, 0.01f, 2, false, Special::None,
     G(e.cfg->power.usable_fraction), P(e.cfg->power.usable_fraction = v), nullptr, nullptr},
    {"power.reserve", "Power", "Reserve", Kind::Number, "W", 0, 500, 1, 0, false, Special::None,
     G(e.cfg->power.reserve_w), P(e.cfg->power.reserve_w = v), nullptr, nullptr},
    {"power.heater", "Power", "Heater rated", Kind::Number, "W", 0, 1000, 1, 0, false, Special::None,
     G(e.cfg->power.nominal_hot_w), P(e.cfg->power.nominal_hot_w = v), nullptr, nullptr},
    {"power.surge", "Power", "Surge", Kind::Number, "x", 0, 10, 0.1f, 1, false, Special::None,
     G(e.cfg->power.surge_factor), P(e.cfg->power.surge_factor = v), nullptr, nullptr},
    {"power.interval", "Power", "Start every", Kind::Number, "s", 0, 60, 0.5f, 1, false, Special::None,
     G(e.cfg->power.start_interval_ms / 1000.0f),
     P(e.cfg->power.start_interval_ms = static_cast<uint32_t>(std::lround(v * 1000))), nullptr, nullptr},
    {"power.budget", "Power", "Budget", Kind::Info, "W", 0, 0, 0, 0, false, Special::None,
     G(e.cfg->power.budget_w()), nullptr, nullptr, nullptr},
    // ---- Safety
    {"safety.stale", "Safety", "Stale after", Kind::Number, "s", 0, 600, 0.5f, 1, false, Special::None,
     G(e.cfg->stale_ms / 1000.0f), P(e.cfg->stale_ms = static_cast<uint32_t>(std::lround(v * 1000))),
     nullptr, nullptr},
    {"safety.runaway_s", "Safety", "Runaway time", Kind::Number, "s", 0, 3600, 5, 0, false, Special::None,
     G(e.cfg->runaway_s), P(e.cfg->runaway_s = static_cast<uint32_t>(std::lround(v))), nullptr, nullptr},
    {"safety.runaway_c", "Safety", "Runaway rise", Kind::Number, "C", 0, 100, 0.5f, 1, false, Special::None,
     G(e.cfg->runaway_rise_c), P(e.cfg->runaway_rise_c = v), nullptr, nullptr},
    {"safety.service_s", "Safety", "Service max", Kind::Number, "s", 0, 3600, 10, 0, false, Special::None,
     G(e.cfg->service_max_on_s), P(e.cfg->service_max_on_s = static_cast<uint32_t>(std::lround(v))),
     nullptr, nullptr},
    {"safety.min_switch", "Safety", "Min switch", Kind::Number, "s", 0, 600, 0.5f, 1, false, Special::None,
     G(e.cfg->min_switch_ms / 1000.0f),
     P(e.cfg->min_switch_ms = static_cast<uint32_t>(std::lround(v * 1000))), nullptr, nullptr},
    {"safety.window", "Safety", "Man. window", Kind::Number, "s", 0, 600, 1, 0, false, Special::None,
     G(e.cfg->window_ms / 1000.0f), P(e.cfg->window_ms = static_cast<uint32_t>(std::lround(v * 1000))),
     nullptr, nullptr},
    // ---- Network
    {"wifi.on", "Network", "Wi-Fi", Kind::Toggle, "", 0, 1, 1, 0, true, Special::None,
     G(e.wifi_on), P(e.wifi_on = v != 0), nullptr, nullptr},
    {"wifi.pass", "Network", "Password", Kind::Text, "", 8, 63, 0, 0, true, Special::WifiPass,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.ssid", "Network", "Name", Kind::Info, "", 0, 0, 0, 0, false, Special::Ssid,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.clients", "Network", "Clients", Kind::Info, "", 0, 0, 0, 0, false, Special::None,
     G(e.clients), nullptr, nullptr, nullptr},
    // ---- Display
    {"display.contrast", "Display", "Contrast", Kind::Number, "", 0, 255, 5, 0, false, Special::None,
     G(e.cfg->contrast), P(e.cfg->contrast = static_cast<uint8_t>(std::lround(v))), nullptr, nullptr},
    {"display.sleep", "Display", "Sleep after", Kind::Number, "s", 0, 86400, 30, 0, false, Special::None,
     G(e.cfg->sleep_s), P(e.cfg->sleep_s = static_cast<uint32_t>(std::lround(v))), nullptr, "never"},
    {"display.rotate", "Display", "Rotate 180", Kind::Toggle, "", 0, 1, 1, 0, false, Special::None,
     G(e.cfg->rotate), P(e.cfg->rotate = v != 0), nullptr, nullptr},
};
#undef G
#undef P

constexpr int kDefCount = sizeof(kDefs) / sizeof(kDefs[0]);
constexpr int kPerChannel = 9;  // the first entries of kDefs have group == nullptr

bool per_channel(int def) { return def < kPerChannel; }

Result fail(const char* msg) {
    Result r;
    std::snprintf(r.msg, sizeof r.msg, "%s", msg);
    return r;
}

bool same_word(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b)
        if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b)))
            return false;
    return !*a && !*b;
}

// ---- sensor choices (DS18B20 ROMs)
uint64_t sensor_value(const Def& d, const Env& e, int ch) {
    switch (d.sp) {
        case Special::CjChannel: return e.cfg->ch[ch].cj_ref;
        case Special::CjTop: return e.cfg->cj_top_rom;
        case Special::CjBottom: return e.cfg->cj_bottom_rom;
        default: return 0;
    }
}

void short_id(uint64_t rom, char* buf, size_t n) {
    std::snprintf(buf, n, "%06llx", static_cast<unsigned long long>((rom >> 8) & 0xFFFFFF));
}

void sensor_format(const Def& d, uint64_t v, char* buf, size_t n) {
    if (d.sp == Special::CjChannel && v == kCjBoard)
        std::snprintf(buf, n, "board");
    else if (d.sp == Special::CjChannel && v == kCjInternal)
        std::snprintf(buf, n, "internal");
    else if (d.sp != Special::CjChannel && v == 0)
        std::snprintf(buf, n, "none");
    else
        short_id(v, buf, n);
}

void number_text(const Def& d, float v, char* buf, size_t n) {
    if (d.zero_text && v == 0)
        std::snprintf(buf, n, "%s", d.zero_text);
    else
        std::snprintf(buf, n, "%.*f%s", d.dec, v, d.unit);
}

Result store_number(const Def& d, Env& e, int ch, float v) {
    if (!std::isfinite(v)) return fail("not a number");
    if (v < d.min || v > d.max) {
        Result r;
        std::snprintf(r.msg, sizeof r.msg, "out of range %g..%g", d.min, d.max);
        return r;
    }
    if (d.check) {
        if (const char* why = d.check(e, ch, v)) return fail(why);
    }
    d.put(e, ch, v);
    Result r;
    r.ok = true;
    r.cfg_changed = true;
    return r;
}

Result changed(const Def& d) {
    Result r;
    r.ok = true;
    r.reboot = d.reboot;
    if (d.sp == Special::WifiPass || std::strncmp(d.name, "wifi.", 5) == 0)
        r.wifi_changed = true;
    else
        r.cfg_changed = true;
    if (d.reboot) std::snprintf(r.msg, sizeof r.msg, "applies after a reboot");
    return r;
}

}  // namespace

int ref_count() { return kPerChannel * kN + (kDefCount - kPerChannel); }

Ref ref_at(int i) {
    if (i < kPerChannel * kN) return {i % kPerChannel, i / kPerChannel};
    return {i - kPerChannel * kN + kPerChannel, -1};
}

bool find(const char* key, Ref* out) {
    if (key[0] == 'c' && key[1] == 'h' && std::isdigit(static_cast<unsigned char>(key[2])) &&
        key[3] == '.') {
        const int ch = key[2] - '0';
        if (ch >= kN) return false;
        for (int d = 0; d < kPerChannel; ++d)
            if (!std::strcmp(key + 4, kDefs[d].name)) {
                *out = {d, ch};
                return true;
            }
        return false;
    }
    for (int d = kPerChannel; d < kDefCount; ++d)
        if (!std::strcmp(key, kDefs[d].name)) {
            *out = {d, -1};
            return true;
        }
    return false;
}

void key_of(Ref r, char* buf, size_t n) {
    if (per_channel(r.def))
        std::snprintf(buf, n, "ch%d.%s", r.ch, kDefs[r.def].name);
    else
        std::snprintf(buf, n, "%s", kDefs[r.def].name);
}

void group_of(Ref r, char* buf, size_t n) {
    if (per_channel(r.def))
        std::snprintf(buf, n, "Channels/TC%d", r.ch);
    else
        std::snprintf(buf, n, "%s", kDefs[r.def].group);
}

Info info(Ref r) {
    const Def& d = kDefs[r.def];
    return {d.label, d.unit, d.kind, d.reboot, d.min, d.max, d.step, d.dec};
}

void format(Ref r, const Env& e, char* buf, size_t n) {
    const Def& d = kDefs[r.def];
    switch (d.sp) {
        case Special::TcType:
            std::snprintf(buf, n, "%c", kTcLetters[e.cfg->ch[r.ch].tc_type & 7]);
            return;
        case Special::CjChannel:
        case Special::CjTop:
        case Special::CjBottom:
            sensor_format(d, sensor_value(d, e, r.ch), buf, n);
            return;
        case Special::WifiPass:
            std::snprintf(buf, n, "%s", e.wifi_pass);
            return;
        case Special::Ssid:
            std::snprintf(buf, n, "%s", e.ssid ? e.ssid : "");
            return;
        default:
            break;
    }
    const float v = d.get(e, r.ch);
    if (d.kind == Kind::Toggle)
        std::snprintf(buf, n, "%s", v != 0 ? "yes" : "no");
    else
        number_text(d, v, buf, n);
}

float get_number(Ref r, const Env& e) {
    const Def& d = kDefs[r.def];
    return d.get ? d.get(e, r.ch) : NAN;
}

int choice_count(Ref r, const Env&) {
    const Def& d = kDefs[r.def];
    if (d.kind == Kind::Toggle) return 2;
    if (d.sp == Special::TcType) return 8;
    return 0;
}

void choice_text(Ref r, const Env&, int i, char* buf, size_t n) {
    const Def& d = kDefs[r.def];
    if (d.kind == Kind::Toggle)
        std::snprintf(buf, n, "%s", i ? "yes" : "no");
    else if (d.sp == Special::TcType && i >= 0 && i < 8)
        std::snprintf(buf, n, "%c", kTcLetters[i]);
    else if (n)
        buf[0] = 0;
}

int choice_index(Ref r, const Env& e) {
    const Def& d = kDefs[r.def];
    if (d.kind == Kind::Toggle || d.sp == Special::TcType) return static_cast<int>(d.get(e, r.ch));
    return -1;
}

Result set_number(Ref r, Env& e, float v) {
    const Def& d = kDefs[r.def];
    if (d.kind != Kind::Number) return fail(d.kind == Kind::Info ? "read-only" : "not a number setting");
    return store_number(d, e, r.ch, v);
}

Result set_choice(Ref r, Env& e, int i) {
    const Def& d = kDefs[r.def];
    if (d.kind == Kind::Info) return fail("read-only");
    if (i < 0 || i >= choice_count(r, e)) return fail("no such choice");
    if (d.kind == Kind::Toggle || d.sp == Special::TcType) {
        d.put(e, r.ch, static_cast<float>(i));
        return changed(d);
    }
    return fail("not a choice setting");
}

Result set_text(Ref r, Env& e, const char* text) {
    const Def& d = kDefs[r.def];
    switch (d.kind) {
        case Kind::Info:
            return fail("read-only");
        case Kind::Number: {
            char* end = nullptr;
            const float v = std::strtof(text, &end);
            if (end == text || *end) return fail("not a number");
            return store_number(d, e, r.ch, v);
        }
        case Kind::Toggle: {
            for (const char* w : {"on", "1", "yes", "true"})
                if (same_word(text, w)) return set_choice(r, e, 1);
            for (const char* w : {"off", "0", "no", "false"})
                if (same_word(text, w)) return set_choice(r, e, 0);
            return fail("use on or off");
        }
        case Kind::Choice: {
            char c[40];
            for (int i = 0; i < choice_count(r, e); ++i) {
                choice_text(r, e, i, c, sizeof c);
                if (same_word(text, c)) return set_choice(r, e, i);
            }
            return fail("no such choice");
        }
        case Kind::Text:
            return fail("not settable");
    }
    return fail("not settable");
}

}  // namespace core
