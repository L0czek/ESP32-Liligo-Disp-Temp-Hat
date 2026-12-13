// Every setting the firmware has, described once. The panel menu, the web settings page
// and the console get/set are all built from this table, so they show the same names,
// ranges and values and apply the same rules (design: docs/superpowers/specs/
// 2026-12-13-settings-everywhere-design.md).
//
// Pure logic: it works on an Env (the settings plus the live facts the rules need), which
// the caller fills under the state lock and persists afterwards.
#pragma once

#include <cstddef>
#include <cstdint>

#include "settings.h"

namespace core {

enum class Kind : uint8_t {
    Number,  // float with unit, range, step
    Choice,  // one of a list (fixed, or the DS18B20s on the bus)
    Toggle,  // yes / no
    Text,    // free text with length limits (Wi-Fi password)
    Info,    // shown, not settable
};

struct SensorSeen {
    uint64_t rom;
    float c;  // NaN: no reading
};

struct Env {
    Settings* cfg = nullptr;             // the caller holds the state lock
    bool heating[kN] = {};               // mode not OFF, or switched on in service mode
    const SensorSeen* sensors = nullptr; // DS18B20s on the bus now
    int nsensors = 0;
    bool wifi_on = true;                 // in/out: the caller stores changes (NVS "wifi")
    char wifi_pass[65] = "";
    bool wifi_client = false;            // false: own access point; true: join home_ssid
    char home_ssid[33] = "";
    char home_pass[65] = "";
    char hostname[33] = "hat";           // <hostname>.local and the DHCP name
    const char* ssid = "";               // shown only: the access point's name
    int clients = 0;
    const char* address = "";            // shown only: IP address, or why there is none
};

// One setting: an entry of the table, and for a channel setting the channel (else -1).
struct Ref {
    int def;
    int ch;
};

struct Info {
    const char* label;  // <= 12 characters (panel line)
    const char* unit;   // "C", "W", "s", "%", "x" or ""
    Kind kind;
    bool reboot;        // applies after a reboot
    float min, max, step;
    uint8_t decimals;
    const char* zero_text;  // shown instead of 0 (e.g. "never"), or nullptr
    const char* help;       // what it does, one or two sentences (web page, console `get`, panel: push held)
};

struct Result {
    bool ok = false;
    bool cfg_changed = false;   // Settings changed: save the NVS blob
    bool wifi_changed = false;  // one of Env's Wi-Fi fields changed: store them
    bool reboot = false;        // takes effect after a reboot
    char msg[48] = "";          // why it was refused, or a note
};

// All settings: every channel's (TC0's, then TC1's, ...) then the others, in menu order.
int ref_count();
Ref ref_at(int i);
bool find(const char* key, Ref* out);              // "ch2.tc_type", "power.supply"
void key_of(Ref r, char* buf, size_t n);
void group_of(Ref r, char* buf, size_t n);         // "Channels/TC2", "Power", ...
Info info(Ref r);

// Value with unit as shown on a panel line (<= 8 characters except Text and Info).
void format(Ref r, const Env& e, char* buf, size_t n);
float get_number(Ref r, const Env& e);
int choice_count(Ref r, const Env& e);             // Choice, and Toggle (no, yes)
void choice_text(Ref r, const Env& e, int i, char* buf, size_t n);
int choice_index(Ref r, const Env& e);

Result set_number(Ref r, Env& e, float v);
Result set_choice(Ref r, Env& e, int i);
Result set_text(Ref r, Env& e, const char* text);  // any kind, parsed from console/web text

// One setting as a JSON object for the web page: key, label, group, kind, unit, range,
// reboot, value (as format), num (Number), choices + index (Choice, Toggle). Returns the
// length, or -1 if it does not fit in n.
int to_json(Ref r, const Env& e, char* buf, size_t n);

// Short name of a DS18B20 for lists: 6 hex digits of its serial (ROM bits 8..31).
void sensor_id(uint64_t rom, char* buf, size_t n);
// Current gain corrected against a meter; NaN when under 0.5 A flows or the meter shows 0.
float calibrated_gain(float gain, float shown_a, float meter_a);
// Decodes a URL-encoded form value in place: %XX and '+'. Malformed escapes stay as they are.
void url_decode(char* s);

}  // namespace core
