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
    WifiPass,   // text: the access point's password
    WifiMode,   // choice: ap, client
    HomeSsid,   // text
    HomePass,   // text: empty or 8..63
    Hostname,   // text: letters, digits, '-'
    Ssid,       // info text
    Address,    // info text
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
    {"wifi.mode", "Network", "Mode", Kind::Choice, "", 0, 1, 1, 0, true, Special::WifiMode,
     G(e.wifi_client), P(e.wifi_client = v != 0), nullptr, nullptr},
    {"wifi.ip", "Network", "IP", Kind::Info, "", 0, 0, 0, 0, false, Special::Address,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.hostname", "Network", "Hostname", Kind::Text, "", 1, 32, 0, 0, true, Special::Hostname,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.home", "Network", "Home network", Kind::Text, "", 0, 32, 0, 0, true, Special::HomeSsid,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.home_pass", "Network", "Home passwd", Kind::Text, "", 0, 63, 0, 0, true, Special::HomePass,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.pass", "Network", "AP password", Kind::Text, "", 8, 63, 0, 0, true, Special::WifiPass,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.ssid", "Network", "AP name", Kind::Info, "", 0, 0, 0, 0, false, Special::Ssid,
     nullptr, nullptr, nullptr, nullptr},
    {"wifi.clients", "Network", "AP clients", Kind::Info, "", 0, 0, 0, 0, false, Special::None,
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

// What each setting does. Kept apart from kDefs so that table stays readable; the host
// test checks every setting has one. Channel settings by their name without "chN.".
struct Help {
    const char* name;
    const char* text;
};
const Help kHelp[] = {
    {"fitted", "Whether a heater and thermocouple are connected to this channel. Only fitted "
               "channels are measured and can heat; unmarking one also switches it off."},
    {"tc_type", "Thermocouple type of the probe on this channel (the letter on it or its cable; "
                "most are K). The wrong type gives wrong temperatures."},
    {"setpoint", "Target temperature in AUTO. The hotplate screen sets it for every heater at "
                 "once; it can never be above Max temp."},
    {"max", "Hard limit: above it the heater is switched off with an alarm, in every mode, "
            "service mode included. Lowering it also lowers the setpoint if needed."},
    {"hyst", "AUTO switches the heater on below setpoint minus this, and off at the setpoint. "
             "Larger means fewer relay clicks and a wider temperature swing."},
    {"manual", "Duty in MAN mode: the heater is on for this share of every Man. window, "
               "without looking at the temperature (Max temp still applies)."},
    {"cj", "Where the cold-junction temperature comes from: board = between U7 and U8 at this "
           "terminal; internal = the MAX31856's own sensor; or a DS18B20 probe by its id."},
    {"cold_w", "Measured peak power of this heater when switched on cold (its inrush). Learned "
               "automatically; used to budget its starts."},
    {"hot_w", "Measured steady power of this heater once hot. Learned automatically; used to "
              "budget it while it runs."},
    {"cj.top", "Which DS18B20 is U7, the sensor at the top end of the terminal row. Channels "
               "set to 'board' interpolate between U7 and U8."},
    {"cj.bottom", "Which DS18B20 is U8, the sensor at the bottom end of the terminal row."},
    {"ina.gain", "Correction factor for the current measurement (shunt tolerance). Set it with "
                 "Calibrate current, against a meter, with current flowing."},
    {"power.supply", "Rated power of the 24 V supply that feeds the heaters."},
    {"power.fraction", "Share of the supply rating heaters may use (0.90 = 90 %): headroom "
                       "for surges and measurement error."},
    {"power.reserve", "Power drawn from the same supply by the controller and relays, "
                      "subtracted from the budget."},
    {"power.heater", "Rated power of one heater. Used, times Surge, as a heater's start cost "
                     "until its real peak has been measured."},
    {"power.surge", "A cold heater draws this many times its rated power when switched on. "
                    "Used to budget starts until the real peak has been measured."},
    {"power.interval", "Minimum time between two heaters switching on, so each start's surge "
                       "is measured before the next one."},
    {"power.budget", "Power the heaters may draw together: supply x usable - reserve. Over it "
                     "for 0.5 s, the last heater started is switched off."},
    {"safety.stale", "A heater is switched off with an alarm if its thermocouple has not given "
                     "a good reading for this long."},
    {"safety.runaway_s", "Heating this long without the temperature rising by Runaway rise "
                         "means the probe is probably not on the heater: it is switched off."},
    {"safety.runaway_c", "The rise expected within Runaway time while a heater is on."},
    {"safety.service_s", "In service mode a heater switched on by hand goes off by itself "
                         "after this long (nothing regulates its temperature then)."},
    {"safety.min_switch", "AUTO never switches a heater's relay more often than this, to "
                          "spare the relays."},
    {"safety.window", "Length of the on/off cycle in MAN mode: Manual duty is the on-share of "
                      "each window. The heaters' windows are staggered."},
    {"wifi.on", "Wi-Fi and the web page on or off. Applies after a reboot."},
    {"wifi.mode", "ap: the controller makes its own network (AP name / AP password). client: "
                  "it joins Home network. Applies after a reboot."},
    {"wifi.ip", "The controller's address: open http://<this>/ or http://<Hostname>.local/. "
                "In client mode, or why it is not connected."},
    {"wifi.hostname", "Name on the network: the web page is at http://<hostname>.local/, and "
                      "routers list it by this name. Applies after a reboot."},
    {"wifi.home", "Client mode: the name (SSID) of the network to join. Applies after a reboot."},
    {"wifi.home_pass", "Client mode: that network's password, empty for an open network. "
                       "Applies after a reboot."},
    {"wifi.pass", "AP mode: the password of the controller's own network (8 to 63 "
                  "characters). Applies after a reboot."},
    {"wifi.ssid", "AP mode: the name of the controller's own network (from its MAC address)."},
    {"wifi.clients", "AP mode: how many devices are connected to the controller's network."},
    {"display.contrast", "Panel brightness, 0 to 255. Lower also slows OLED burn-in."},
    {"display.sleep", "Panel goes dark after this long without a key press (0 = never). Alarms "
                      "and any key wake it."},
    {"display.rotate", "Turn the picture upside down, for a panel mounted the other way."},
};

const char* help_for(const char* name) {
    for (const Help& h : kHelp)
        if (!std::strcmp(h.name, name)) return h.text;
    return nullptr;
}

constexpr int kDefCount = sizeof(kDefs) / sizeof(kDefs[0]);
constexpr int kPerChannel = 9;  // the first entries of kDefs have group == nullptr

bool per_channel(int def) { return def < kPerChannel; }

Result fail(const char* msg) {
    Result r;
    std::snprintf(r.msg, sizeof r.msg, "%s", msg);
    return r;
}

// The Env buffer a text setting edits.
char* text_buf(Special sp, Env& e, size_t* cap) {
    switch (sp) {
        case Special::WifiPass: *cap = sizeof e.wifi_pass; return e.wifi_pass;
        case Special::HomeSsid: *cap = sizeof e.home_ssid; return e.home_ssid;
        case Special::HomePass: *cap = sizeof e.home_pass; return e.home_pass;
        case Special::Hostname: *cap = sizeof e.hostname; return e.hostname;
        default: *cap = 0; return nullptr;
    }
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

constexpr int kMaxChoices = 24;

bool is_sensor(const Def& d) {
    return d.sp == Special::CjChannel || d.sp == Special::CjTop || d.sp == Special::CjBottom;
}

const SensorSeen* seen(const Env& e, uint64_t rom) {
    for (int i = 0; i < e.nsensors; ++i)
        if (e.sensors[i].rom == rom) return &e.sensors[i];
    return nullptr;
}

int probe_of(const Env& e, uint64_t rom) {  // channel using this ROM as its probe, or -1
    for (int n = 0; n < kN; ++n)
        if (e.cfg->ch[n].cj_ref == rom) return n;
    return -1;
}

// The values a sensor setting can take now: fixed words first, then the sensors on the
// bus it may use, then its present value if that sensor is not on the bus (still shown).
int sensor_list(const Def& d, const Env& e, int ch, uint64_t* out) {
    int n = 0;
    auto add = [&](uint64_t v) {
        for (int i = 0; i < n; ++i)
            if (out[i] == v) return;
        if (n < kMaxChoices) out[n++] = v;
    };
    if (d.sp == Special::CjChannel) {
        add(kCjBoard);
        add(kCjInternal);
    } else {
        add(0);
    }
    const uint64_t other = d.sp == Special::CjTop ? e.cfg->cj_bottom_rom : e.cfg->cj_top_rom;
    for (int i = 0; i < e.nsensors; ++i) {
        const uint64_t rom = e.sensors[i].rom;
        if (d.sp == Special::CjChannel) {
            if (rom == e.cfg->cj_top_rom || rom == e.cfg->cj_bottom_rom) continue;
        } else if (rom == other || probe_of(e, rom) >= 0) {
            continue;
        }
        add(rom);
    }
    add(sensor_value(d, e, ch));
    return n;
}

// Why this sensor cannot be used here, or nullptr.
const char* sensor_rule(const Def& d, const Env& e, uint64_t rom, char* buf, size_t n) {
    const bool word = d.sp == Special::CjChannel ? rom == kCjBoard || rom == kCjInternal : rom == 0;
    if (word) return nullptr;
    if (d.sp == Special::CjChannel)
        return rom == e.cfg->cj_top_rom || rom == e.cfg->cj_bottom_rom ? "that is U7/U8" : nullptr;
    const int p = probe_of(e, rom);
    if (p >= 0) {
        std::snprintf(buf, n, "TC%d's probe", p);
        return buf;
    }
    if (d.sp == Special::CjTop && rom == e.cfg->cj_bottom_rom) return "that is U8";
    if (d.sp == Special::CjBottom && rom == e.cfg->cj_top_rom) return "that is U7";
    return nullptr;
}

void sensor_put(const Def& d, Env& e, int ch, uint64_t v) {
    if (d.sp == Special::CjChannel) e.cfg->ch[ch].cj_ref = v;
    if (d.sp == Special::CjTop) e.cfg->cj_top_rom = v;
    if (d.sp == Special::CjBottom) e.cfg->cj_bottom_rom = v;
}

// Refused while heating: what a channel measures (fitted, type, its cold junction), and
// U7/U8, which every board-referenced channel measures with.
// While U7/U8 are unassigned the measure task takes the two sensors no channel uses as a
// probe, so a channel's probe moving onto or off a DS18B20 changes the board reference.
bool auto_board_pair(const Env& e) { return e.cfg->cj_top_rom == 0 && e.cfg->cj_bottom_rom == 0; }

const char* stop_message(const bool stop[kN], char* buf, size_t n);

const char* board_users_rule(const Env& e, char* buf, size_t n) {
    bool stop[kN] = {};
    for (int c = 0; c < kN; ++c) stop[c] = e.heating[c] && e.cfg->ch[c].cj_ref == kCjBoard;
    return stop_message(stop, buf, n);
}

const char* heating_rule(const Def& d, const Env& e, int ch, char* buf, size_t n) {
    bool stop[kN] = {};
    if (d.sp == Special::CjTop || d.sp == Special::CjBottom) {
        for (int c = 0; c < kN; ++c) stop[c] = e.heating[c] && e.cfg->ch[c].cj_ref == kCjBoard;
    } else if (ch >= 0 && (d.sp == Special::TcType || d.sp == Special::CjChannel ||
                           !std::strcmp(d.name, "fitted"))) {
        stop[ch] = e.heating[ch];
        if (d.sp == Special::CjChannel && auto_board_pair(e) && e.cfg->ch[ch].cj_ref > kCjInternal)
            for (int c = 0; c < kN; ++c) stop[c] |= e.heating[c] && e.cfg->ch[c].cj_ref == kCjBoard;
    }
    return stop_message(stop, buf, n);
}

const char* stop_message(const bool stop[kN], char* buf, size_t n) {
    size_t len = 0;
    for (int c = 0; c < kN; ++c) {
        if (!stop[c]) continue;
        len += std::snprintf(buf + len, n - len, len ? ", TC%d" : "stop TC%d", c);
        if (len >= n) len = n - 1;
    }
    if (!len) return nullptr;
    std::snprintf(buf + len, n - len, " first");
    return buf;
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
    if (std::strncmp(d.name, "wifi.", 5) == 0)
        r.wifi_changed = true;
    else
        r.cfg_changed = true;
    if (d.reboot) std::snprintf(r.msg, sizeof r.msg, "applies after a reboot");
    return r;
}

Result set_sensor(const Def& d, Env& e, int ch, uint64_t rom) {
    char buf[48];
    if (const char* why = sensor_rule(d, e, rom, buf, sizeof buf)) return fail(why);
    if (d.sp == Special::CjChannel && rom > kCjInternal && auto_board_pair(e))
        if (const char* why = board_users_rule(e, buf, sizeof buf)) return fail(why);
    sensor_put(d, e, ch, rom);
    return changed(d);
}

// Text to a sensor value: a word (board, internal, none), a 6-digit id of a known sensor,
// or a full 16-digit ROM.
bool find_sensor(const Def& d, const Env& e, int ch, const char* text, uint64_t* rom) {
    uint64_t l[kMaxChoices];
    const int cnt = sensor_list(d, e, ch, l);
    char id[24];
    for (int i = 0; i < cnt; ++i) {
        sensor_format(d, l[i], id, sizeof id);
        if (same_word(text, id)) {
            *rom = l[i];
            return true;
        }
    }
    auto try_rom = [&](uint64_t v) {
        if (v <= kCjInternal) return false;
        short_id(v, id, sizeof id);
        if (!same_word(text, id)) return false;
        *rom = v;
        return true;
    };
    for (int i = 0; i < e.nsensors; ++i)
        if (try_rom(e.sensors[i].rom)) return true;
    if (try_rom(e.cfg->cj_top_rom) || try_rom(e.cfg->cj_bottom_rom)) return true;
    for (int n = 0; n < kN; ++n)
        if (try_rom(e.cfg->ch[n].cj_ref)) return true;
    if (std::strlen(text) == 16) {
        char* end = nullptr;
        const unsigned long long v = std::strtoull(text, &end, 16);
        if (!*end && v > kCjInternal) {
            *rom = v;
            return true;
        }
    }
    return false;
}

}  // namespace

void sensor_id(uint64_t rom, char* buf, size_t n) { short_id(rom, buf, n); }

float calibrated_gain(float gain, float shown_a, float meter_a) {
    if (!(shown_a >= 0.5f) || !(meter_a > 0)) return NAN;
    return gain * meter_a / shown_a;
}

void url_decode(char* s) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    char* out = s;
    for (const char* in = s; *in; ++in) {
        if (*in == '+') {
            *out++ = ' ';
        } else if (*in == '%' && hex(in[1]) >= 0 && hex(in[2]) >= 0) {
            *out++ = static_cast<char>(hex(in[1]) * 16 + hex(in[2]));
            in += 2;
        } else {
            *out++ = *in;
        }
    }
    *out = 0;
}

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
    return {d.label, d.unit, d.kind, d.reboot, d.min, d.max, d.step, d.dec, d.zero_text, help_for(d.name)};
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
        case Special::HomeSsid:
        case Special::HomePass:
        case Special::Hostname: {
            size_t cap;
            std::snprintf(buf, n, "%s", text_buf(d.sp, const_cast<Env&>(e), &cap));
            return;
        }
        case Special::WifiMode:
            std::snprintf(buf, n, "%s", e.wifi_client ? "client" : "ap");
            return;
        case Special::Ssid:
            std::snprintf(buf, n, "%s", e.ssid ? e.ssid : "");
            return;
        case Special::Address:
            std::snprintf(buf, n, "%s", e.address ? e.address : "");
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

int choice_count(Ref r, const Env& e) {
    const Def& d = kDefs[r.def];
    if (is_sensor(d)) {
        uint64_t l[kMaxChoices];
        return sensor_list(d, e, r.ch, l);
    }
    if (d.kind == Kind::Toggle || d.sp == Special::WifiMode) return 2;
    if (d.sp == Special::TcType) return 8;
    return 0;
}

void choice_text(Ref r, const Env& e, int i, char* buf, size_t n) {
    const Def& d = kDefs[r.def];
    if (is_sensor(d)) {
        uint64_t l[kMaxChoices];
        const int cnt = sensor_list(d, e, r.ch, l);
        if (i < 0 || i >= cnt) {
            if (n) buf[0] = 0;
            return;
        }
        char id[12];
        sensor_format(d, l[i], id, sizeof id);
        const bool word = d.sp == Special::CjChannel ? i < 2 : i < 1;
        const SensorSeen* s = word ? nullptr : seen(e, l[i]);
        if (word)
            std::snprintf(buf, n, "%s", id);
        else if (s && !std::isnan(s->c))
            std::snprintf(buf, n, "%s %.1fC", id, s->c);
        else
            std::snprintf(buf, n, "%s --", id);
        return;
    }
    if (d.kind == Kind::Toggle)
        std::snprintf(buf, n, "%s", i ? "yes" : "no");
    else if (d.sp == Special::WifiMode && i >= 0 && i < 2)
        std::snprintf(buf, n, "%s", i ? "client" : "ap");
    else if (d.sp == Special::TcType && i >= 0 && i < 8)
        std::snprintf(buf, n, "%c", kTcLetters[i]);
    else if (n)
        buf[0] = 0;
}

int choice_index(Ref r, const Env& e) {
    const Def& d = kDefs[r.def];
    if (is_sensor(d)) {
        uint64_t l[kMaxChoices];
        const int cnt = sensor_list(d, e, r.ch, l);
        const uint64_t v = sensor_value(d, e, r.ch);
        for (int i = 0; i < cnt; ++i)
            if (l[i] == v) return i;
        return -1;
    }
    if (d.kind == Kind::Toggle || d.sp == Special::TcType || d.sp == Special::WifiMode)
        return static_cast<int>(d.get(e, r.ch));
    return -1;
}

Result set_number(Ref r, Env& e, float v) {
    const Def& d = kDefs[r.def];
    char why[48];
    if (heating_rule(d, e, r.ch, why, sizeof why)) return fail(why);
    if (d.kind != Kind::Number) return fail(d.kind == Kind::Info ? "read-only" : "not a number setting");
    return store_number(d, e, r.ch, v);
}

Result set_choice(Ref r, Env& e, int i) {
    const Def& d = kDefs[r.def];
    if (d.kind == Kind::Info) return fail("read-only");
    char why[48];
    if (heating_rule(d, e, r.ch, why, sizeof why)) return fail(why);
    if (is_sensor(d)) {
        uint64_t l[kMaxChoices];
        if (i < 0 || i >= sensor_list(d, e, r.ch, l)) return fail("no such choice");
        return set_sensor(d, e, r.ch, l[i]);
    }
    if (i < 0 || i >= choice_count(r, e)) return fail("no such choice");
    if (d.kind == Kind::Toggle || d.sp == Special::TcType || d.sp == Special::WifiMode) {
        d.put(e, r.ch, static_cast<float>(i));
        return changed(d);
    }
    return fail("not a choice setting");
}

Result set_text(Ref r, Env& e, const char* text) {
    const Def& d = kDefs[r.def];
    char why[48];
    if (d.kind != Kind::Info && heating_rule(d, e, r.ch, why, sizeof why)) return fail(why);
    if (is_sensor(d)) {
        uint64_t rom = 0;
        if (!find_sensor(d, e, r.ch, text, &rom)) return fail("no such sensor");
        return set_sensor(d, e, r.ch, rom);
    }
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
        case Kind::Text: {
            const size_t len = std::strlen(text);
            Result res;
            if (d.sp == Special::HomePass && len > 0 && len < 8) {
                std::snprintf(res.msg, sizeof res.msg, "empty, or 8 to 63 characters");
                return res;
            }
            if (len < d.min || len > d.max) {
                std::snprintf(res.msg, sizeof res.msg, "%g to %g characters", d.min, d.max);
                return res;
            }
            if (d.sp == Special::Hostname) {
                for (const char* c = text; *c; ++c)
                    if (!std::isalnum(static_cast<unsigned char>(*c)) && *c != '-')
                        return fail("letters, digits and - only");
                if (text[0] == '-' || text[len - 1] == '-') return fail("no - at either end");
            }
            size_t cap;
            char* dst = text_buf(d.sp, e, &cap);
            if (!dst) return fail("not settable");
            std::snprintf(dst, cap, "%s", text);
            return changed(d);
        }
    }
    return fail("not settable");
}

}  // namespace core

namespace core {
namespace {

struct Json {
    char* buf;
    size_t cap, len = 0;
    bool full = false;
    void raw(const char* s) {
        for (; *s; ++s) put(*s);
    }
    void put(char c) {
        if (len + 1 >= cap) {
            full = true;
            return;
        }
        buf[len++] = c;
        buf[len] = 0;
    }
    void str(const char* s) {
        put('"');
        for (; *s; ++s) {
            const unsigned char c = static_cast<unsigned char>(*s);
            if (c == '"' || c == '\\') {
                put('\\');
                put(*s);
            } else if (c < 0x20) {
                char u[8];
                std::snprintf(u, sizeof u, "\\u%04x", c);
                raw(u);
            } else {
                put(*s);
            }
        }
        put('"');
    }
    void field(const char* k) {
        if (buf[len - 1] != '{') put(',');
        str(k);
        put(':');
    }
    void num(const char* k, float v) {
        field(k);
        char t[24];
        if (std::isfinite(v))
            std::snprintf(t, sizeof t, "%g", v);
        else
            std::snprintf(t, sizeof t, "null");
        raw(t);
    }
};

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Number: return "number";
        case Kind::Choice: return "choice";
        case Kind::Toggle: return "toggle";
        case Kind::Text: return "text";
        case Kind::Info: return "info";
    }
    return "info";
}

}  // namespace

int to_json(Ref r, const Env& e, char* buf, size_t n) {
    if (n < 2) return -1;
    Json j{buf, n};
    buf[0] = 0;
    char t[80];
    const Info in = info(r);
    j.put('{');
    j.field("key");
    key_of(r, t, sizeof t);
    j.str(t);
    j.field("label");
    j.str(in.label);
    j.field("group");
    group_of(r, t, sizeof t);
    j.str(t);
    j.field("kind");
    j.str(kind_name(in.kind));
    j.field("unit");
    j.str(in.unit);
    if (in.kind == Kind::Number || in.kind == Kind::Text) {
        j.num("min", in.min);
        j.num("max", in.max);
        j.num("step", in.step);
    }
    j.field("reboot");
    j.raw(in.reboot ? "true" : "false");
    j.field("help");
    j.str(in.help ? in.help : "");
    j.field("value");
    format(r, e, t, sizeof t);
    j.str(t);
    if (in.kind == Kind::Number) j.num("num", get_number(r, e));
    if (in.kind == Kind::Choice || in.kind == Kind::Toggle) {
        j.field("choices");
        j.put('[');
        const int cnt = choice_count(r, e);
        for (int i = 0; i < cnt; ++i) {
            if (i) j.put(',');
            choice_text(r, e, i, t, sizeof t);
            j.str(t);
        }
        j.put(']');
        j.num("index", static_cast<float>(choice_index(r, e)));
    }
    j.put('}');
    return j.full ? -1 : static_cast<int>(j.len);
}

}  // namespace core
