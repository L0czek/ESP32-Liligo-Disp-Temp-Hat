# Settings everywhere Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Every setting is described once in a table; the panel menu, a web Settings view and console `settings`/`get`/`set` are built from it.

**Architecture:** The table and all its rules are pure logic in `components/core` (host-tested), working on a `core::Env` (settings + the live facts the rules need). The panel menu is a pure state machine in `components/gfx` (host-tested and rendered) that talks to the app through a small host interface. `main/` only builds the `Env` under the lock, persists results after the lock, and wires the menu, console and web to it.

**Tech Stack:** ESP-IDF v6.1.1 (Docker `espressif/idf:v6.1.1`), C++17, esp_http_server, esp_console, host tests with CMake (`test/host`).

**Spec:** `docs/superpowers/specs/2026-12-13-settings-everywhere-design.md`

## Global Constraints

- The `Settings` struct layout must not change (moving it to another header is fine): no `kSettingsVersion` bump, so the U7/U8 assignment and fitted channels in NVS survive.
- Ranges are raw: they keep a value meaningful and give the encoder an end, never keep a protection on. 0 is allowed wherever the type allows it.
- Refused while heating ("heating" = mode not OFF, or switched on in service mode): `fitted`, `tc_type`, `cj` of that channel. `cj.top`/`cj.bottom` refused while any channel with `cj` = board heats. Message names the channels: `stop TC0, TC2 first`.
- Setpoint above the channel's max temperature: refused. Lowering max below the setpoint: setpoint follows max (*plan's call*, keeps the invariant every reader assumes).
- Wi-Fi settings apply after reboot and every front end says so (`Result::reboot`).
- Hold `g_cfg`/`g_live` only for copies, never across NVS or other I/O.
- BACK held 2 s is STOP in every menu and editor. Service mode is not offered on the web.
- Commits: message body explains why; `git -c commit.gpgsign=false commit` (user away, asked for it).
- Host tests: `cmake -S test/host -B $SCRATCH/build-host && cmake --build $SCRATCH/build-host && $SCRATCH/build-host/test_core && $SCRATCH/build-host/test_settings && $SCRATCH/build-host/test_menu` (each prints `all passed`).
- Firmware build: `docker run --rm -v $PWD:/project -w /project -u $(id -u):$(id -g) -e HOME=/tmp espressif/idf:v6.1.1 bash -c '. /opt/esp/idf/export.sh >/dev/null 2>&1; idf.py build'` in `firmware/`, ends with `Project build complete`.

## Review Focus

1. A probe that disappears from the bus while assigned: the channel's `cj` value and the U7/U8 values must still display (as the ROM, no temperature) and stay selectable; choosing it again must not be refused for "not found". → test `sensor_missing_still_shown` (Task 2).
2. Console/web text input with junk (`set ch2.max abc`, `set ch2.max 12x`, empty value, `ch9.max`, `ch.max`): refused with a message, nothing written. → test `parse_rejects_junk` (Task 1).
3. Web values containing `&`, `+`, `%`, spaces (passwords): URL-decoded exactly once. → test `url_decode_cases` (Task 2).
4. The menu open when STOP latches or an alarm pops up: alarm popup on top, menu still there after acknowledging; STOP screen replaces the hotplate but an open menu keeps working. → on-board check, Task 6 Step 4.
5. Editing a number on the panel while someone changes it on the web: storing writes the edited value; cancelling (BACK) must not write the old value back. → test `menu_back_does_not_write` (Task 5).

---

### Task 1: Settings table core: keys, numbers, toggles, choices, text parsing

**Files:**
- Create: `components/core/include/settings.h` (move `ChannelCfg`, `Settings` from `main/app.h`, namespace `core`, unchanged layout; it needs `board.h`, `power_manager.h`, `thermo.h`)
- Create: `components/core/include/setting_table.h`, `components/core/src/setting_table.cpp`
- Modify: `main/app.h` (include `settings.h`, `using core::ChannelCfg; using core::Settings;`), `components/core/CMakeLists.txt` (add src)
- Test: `test/host/test_settings.cpp`, `test/host/CMakeLists.txt` (target `test_settings`)

**Interfaces (Produces, used by every later task):**
```cpp
namespace core {
enum class Kind : uint8_t { Number, Choice, Toggle, Text, Info };
struct SensorSeen { uint64_t rom; float c; };          // DS18B20 on the bus now
struct Env {
    Settings* cfg;                                     // caller holds the lock
    bool heating[board::kChannels] = {};
    const SensorSeen* sensors = nullptr; int nsensors = 0;
    bool wifi_on = true; char wifi_pass[65] = "";      // in/out
    const char* ssid = ""; int clients = 0;            // shown only
};
struct Ref { int def; int ch; };                       // ch = -1: not a channel setting
struct Info { const char* label; const char* unit; Kind kind; bool reboot;
              float min, max, step; uint8_t decimals; };
struct Result { bool ok; bool cfg_changed; bool wifi_changed; bool reboot; char msg[48]; };
int ref_count();                 // global settings + channel ones expanded, menu order
Ref ref_at(int i);
bool find(const char* key, Ref* out);                  // "ch2.tc_type", "power.supply"
void key_of(Ref r, char* buf, size_t n);
void group_of(Ref r, char* buf, size_t n);             // "Channels/TC2", "Power", ...
Info info(Ref r);
void format(Ref r, const Env& e, char* buf, size_t n); // panel line value, <= 8 chars except Text/Info
float get_number(Ref r, const Env& e);
int choice_count(Ref r, const Env& e);                 // Choice and Toggle (2)
void choice_text(Ref r, const Env& e, int i, char* buf, size_t n);
int choice_index(Ref r, const Env& e);
Result set_number(Ref r, Env& e, float v);
Result set_choice(Ref r, Env& e, int i);
Result set_text(Ref r, Env& e, const char* text);      // any kind, from console/web text
}
```

The table, in this order (key, label ≤ 12 chars, kind, unit, min–max, step, decimals; per-channel keys are `chN.<name>`, group `Channels/TCN`):

| Key | Label | Kind | Unit | Range / step / dec | Stored in |
|---|---|---|---|---|---|
| ch.fitted | Fitted | Toggle | | | `ch[n].enabled` |
| ch.tc_type | Type | Choice B E J K N R S T | | | `ch[n].tc_type` |
| ch.setpoint | Setpoint | Number | C | 0–1800 / 1 / 0 | `ch[n].setpoint_c` |
| ch.max | Max temp | Number | C | 0–1800 / 1 / 0 | `ch[n].max_c` |
| ch.hyst | Hysteresis | Number | C | 0–100 / 0.5 / 1 | `ch[n].hyst_c` |
| ch.manual | Manual duty | Number | % | 0–100 / 5 / 0 | `ch[n].manual_pct` (u8) |
| ch.cj | Cold junct. | Choice (sensor, Task 2) | | | `ch[n].cj_ref` |
| ch.cold_w | Cold peak | Info | W | dec 0 | `learned_cold_w[n]` |
| ch.hot_w | Hot power | Info | W | dec 0 | `learned_hot_w[n]` |
| cj.top | U7 (top) | Choice (sensor, Task 2) | | | `cj_top_rom` |
| cj.bottom | U8 (bottom) | Choice (sensor, Task 2) | | | `cj_bottom_rom` |
| ina.gain | Current gain | Number | | 0–10 / 0.001 / 4 | `ina_gain` |
| power.supply | Supply | Number | W | 0–5000 / 10 / 0 | `power.supply_w` |
| power.fraction | Usable | Number | | 0–1 / 0.01 / 2 | `power.usable_fraction` |
| power.reserve | Reserve | Number | W | 0–500 / 1 / 0 | `power.reserve_w` |
| power.heater | Heater rated | Number | W | 0–1000 / 1 / 0 | `power.nominal_hot_w` |
| power.surge | Surge | Number | x | 0–10 / 0.1 / 1 | `power.surge_factor` |
| power.interval | Start every | Number | s | 0–60 / 0.5 / 1 | `power.start_interval_ms` (ms ↔ s) |
| power.budget | Budget | Info | W | dec 0 | `power.budget_w()` |
| safety.stale | Stale after | Number | s | 0–600 / 0.5 / 1 | `stale_ms` (ms ↔ s) |
| safety.runaway_s | Runaway time | Number | s | 0–3600 / 5 / 0 | `runaway_s` |
| safety.runaway_c | Runaway rise | Number | C | 0–100 / 0.5 / 1 | `runaway_rise_c` |
| safety.service_s | Service max | Number | s | 0–3600 / 10 / 0 | `service_max_on_s` |
| safety.min_switch | Min switch | Number | s | 0–600 / 0.5 / 1 | `min_switch_ms` (ms ↔ s) |
| safety.window | Man. window | Number | s | 0–600 / 1 / 0 | `window_ms` (ms ↔ s) |
| wifi.on | Wi-Fi | Toggle, reboot | | | `Env::wifi_on` |
| wifi.pass | Password | Text 8–63, reboot | | | `Env::wifi_pass` |
| wifi.ssid | Name | Info | | | `Env::ssid` |
| wifi.clients | Clients | Info | | dec 0 | `Env::clients` |
| display.contrast | Contrast | Number | | 0–255 / 5 / 0 | `contrast` (u8) |
| display.sleep | Sleep after | Number | s | 0–86400 / 30 / 0, 0 shows `never` | `sleep_s` |
| display.rotate | Rotate 180 | Toggle | | | `rotate` |

Groups in menu order: `Channels`, `Sensors` (cj.*, ina.gain), `Power`, `Safety`, `Network` (wifi.*), `Display`. `ref_count()` lists channel settings first (TC0's nine, TC1's, …), then the rest in table order.

- [ ] **Step 1: Write failing tests** in `test/host/test_settings.cpp` (same CHECK/NEAR macros as `test_core.cpp`):
  - `keys_round_trip`: for every `i < ref_count()`, `key_of(ref_at(i))` then `find` gives the same Ref; `find("ch2.tc_type")` → ch 2; `find("ch8.max")`, `find("ch.max")`, `find("nope")` → false.
  - `numbers_and_ranges`: `set_text(ch3.max, "400")` ok, `cfg.ch[3].max_c == 400`, `cfg_changed`; `set_number(ch3.max, 2000)` → !ok, unchanged; `set_text(power.interval, "2.5")` → `start_interval_ms == 2500`; `format(power.interval)` == `"2.5s"`; `format(display.sleep)` with 0 == `"never"`; `set_text(safety.runaway_s,"0")` ok (raw ranges).
  - `setpoint_vs_max`: max 350, `set_number(ch0.setpoint, 360)` → !ok; `set_number(ch0.max, 100)` with setpoint 180 → ok and setpoint == 100.
  - `parse_rejects_junk`: `"abc"`, `"12x"`, `""` for ch2.max → !ok, unchanged, `msg` non-empty.
  - `toggles_and_choices`: `set_text(ch1.fitted,"on")` → enabled; `"off"`, `"0"`, `"1"`, `"yes"`, `"no"` accepted; `set_text(ch1.tc_type,"j")` → tc_type 2; `choice_count(ch1.tc_type) == 8`; `format(ch1.tc_type)` == `"J"`.
  - `info_is_read_only`: `set_text(power.budget,"1")` → !ok; `format(power.budget)` == `"440W"` with defaults.
- [ ] **Step 2: Run** the host test command. Expected: `test_settings` fails to compile (no `setting_table.h`).
- [ ] **Step 3: Implement** `settings.h` move and `setting_table.{h,cpp}`. One static array of definitions; a definition's storage is a pair of captureless lambdas (`float get(const Env&, int ch)` / `void put(Env&, int ch, float)`) for Number/Info/Toggle/Choice, so ms ↔ s scaling and u8/u32 casts live in the table entry. Number parsing with `strtof` requiring the whole string consumed. `msg` texts: `"out of range 0..1800"`, `"not a number"`, `"read-only"`, `"above max temp"`.
- [ ] **Step 4: Run** host tests. Expected: all three binaries print `all passed`; firmware build passes.
- [ ] **Step 5: Commit** `core: one table describing every setting`.

### Task 2: Sensor choices, refusals while heating, Wi-Fi text, helpers

**Files:**
- Modify: `components/core/include/setting_table.h`, `components/core/src/setting_table.cpp`
- Test: `test/host/test_settings.cpp`

**Interfaces (Produces):**
```cpp
namespace core {
float calibrated_gain(float gain, float shown_a, float meter_a); // NaN if shown_a < 0.5 or meter_a <= 0
void url_decode(char* s);                                        // in place: %XX and '+'
void sensor_id(uint64_t rom, char* buf, size_t n);               // 6 hex digits: bits 8..31 of the ROM
}
```
Sensor choices: `ch.cj` → `board`, `internal`, then every sensor in `Env::sensors` except the ROMs assigned as U7/U8; `cj.top`/`cj.bottom` → `none`, then every sensor except channel probes and the other U-sensor. If the stored ROM is not on the bus it is appended as an extra choice. `choice_text` = `"755a03 25.1C"` (or `"755a03 --"` when not seen); `format` = `"755a03"`, `board`, `internal`, `none`. `set_text` accepts the choice word, the 6-digit id or the full 16-digit ROM.

- [ ] **Step 1: Write failing tests:**
  - `sensor_choices`: sensors {U7 rom A, probe rom B}, `cj_top_rom = A`: `ch0.cj` choices are `board, internal, <B>`; `set_text(ch0.cj, id(B))` ok → `cj_ref == B`; `set_text(ch0.cj, full hex of A)` → !ok `"that is U7/U8"`; `set_text(cj.bottom, id(B))` → !ok (`"TC0's probe"`).
  - `sensor_missing_still_shown`: `cj_ref = C` (not on the bus) → `format` == id(C), `choice_index` points at an entry whose text ends `--`, `set_choice` to it → ok.
  - `refused_while_heating`: `heating[2]=true`: `ch2.tc_type`, `ch2.fitted`, `ch2.cj` → !ok, msg `"stop TC2 first"`; `ch2.setpoint` → ok. `heating[0]=heating[2]=true`, both `cj = board`: `cj.top` → !ok msg `"stop TC0, TC2 first"`; channel 0 set to internal and channel 2 to board → msg `"stop TC2 first"`.
  - `wifi_text`: `set_text(wifi.pass,"short")` → !ok; `"12345678"` → ok, `wifi_changed`, `reboot`, `Env::wifi_pass` holds it; `set_text(wifi.on,"off")` → `wifi_on == false`, `reboot`.
  - `url_decode_cases`: `"a%26b+c%25"` → `"a&b c%"`; `"%2"` stays `"%2"`; `"%zz"` stays.
  - `calibration`: `calibrated_gain(1.0, 2.0, 2.2)` ≈ 1.1; shown 0.3 → NaN; meter 0 → NaN.
- [ ] **Step 2: Run** host tests: the new checks fail.
- [ ] **Step 3: Implement.** Refusal check runs before parsing; lock kinds per definition: none / this channel / any board-referenced channel.
- [ ] **Step 4: Run** host tests: all passed.
- [ ] **Step 5: Commit** `core: sensor choices and refusals while heating in the settings table`.

### Task 3: App access layer, actions, settings applied live

**Files:**
- Create: `main/settings_access.h`, `main/settings_access.cpp`
- Modify: `main/app.h` (`Live::learned_reset`), `main/state.cpp`, `main/power_task.cpp`, `main/ui_task.cpp` (contrast, sleep, rotate re-read each tick; apply rotate/contrast on change), `main/CMakeLists.txt`

**Interfaces (Produces):**
```cpp
namespace app {
void read_settings(const std::function<void(const core::Env&)>& f);       // lock + Env
core::Result change_setting(const std::function<core::Result(core::Env&)>& f);
    // lock + Env + f; after unlocking: settings_save() if cfg_changed,
    // wifi_set_on / wifi_set_pass if wifi_changed
void reset_learned();                                 // power task zeroes learned powers
bool calibrate_current(float meter_a, char* msg, size_t n);  // uses g_live.amps, saves
}
```
- [ ] **Step 1:** Implement. `heating[n] = mode != Off || service_on`. Sensors from `g_live.ow` (`ok` ones, temperature; others with NaN). Power task: when `learned_reset` is set, `set_learned(k,0,0)` for all, zero `g_cfg.learned_*`, mark dirty, clear the flag. `calibrate_current` refuses with `"need at least 0.5 A flowing"`.
- [ ] **Step 2: Run** firmware build: `Project build complete`.
- [ ] **Step 3: Commit** `Firmware: settings reached through the table, display settings applied live`.

### Task 4: Console: settings / get / set

**Files:** Modify `main/console.cpp`.

- [ ] **Step 1:** Add `settings [prefix]` (one line per setting: `key = value  label [after reboot]`, filtered by key or group prefix), `get <key>` (value, label, range/choices), `set <key> <value...>` (rest of the line joined by spaces; prints `ok`, `ok (after reboot)` or the refusal). Remove `cj`, the setting forms of `ch` (keep `ch <n> auto|man|stop`), `wifi on|off|pass`, `power <key> <value>`. `power` shows only and gains `power reset` (reset_learned) and `power calibrate <A>`. `ow` keeps the roles, printing the 6-digit id too. Help texts name the new forms.
- [ ] **Step 2:** Build, flash (bridge stopped first, app only at 0x20000), restart the bridge, then over the console: `settings ch0` lists nine entries; `set ch0.hyst 2.5` → ok; `get ch0.hyst` → 2.5; `set ch0.max abc` → refused; `set ch0.tc_type K` with channel 0 OFF → ok; `set cj.top <id of U7>` → ok; `settings cj` shows U7/U8 ids `755a03`/`755449`; `status` unchanged.
- [ ] **Step 3: Commit** `Firmware: console settings through the table; old setting commands removed`.

### Task 5: Panel menu (pure, host-tested)

**Files:**
- Create: `components/gfx/include/menu.h`, `components/gfx/src/menu.cpp`, `components/gfx/include/input.h` (`enum class Ev { None, Rotate, Push, PushLong, Confirm, Back, BackLong }` moved from `ui_task.cpp`)
- Modify: `components/gfx/CMakeLists.txt`, `components/gfx/src/screens.cpp` + `screens.h` (list and editors drawing)
- Test: `test/host/test_menu.cpp`, `test/host/render_screens.cpp` (menu frames)

**Interfaces (Produces):**
```cpp
namespace gfx {
struct MenuHost {
    virtual void read(const std::function<void(const core::Env&)>& f) = 0;
    virtual core::Result change(const std::function<core::Result(core::Env&)>& f) = 0;
    virtual void reset_learned() = 0;
    virtual bool calibrate_current(float meter_a, char* msg, size_t n) = 0;
    virtual ~MenuHost() = default;
};
enum class MenuExit { None, Closed, Service };
class Menu {
public:
    explicit Menu(MenuHost& h);
    void open();                       // top level
    bool active() const;
    MenuExit event(Ev ev, int detents);
    void draw(Framebuffer& fb, bool blink);
};
}
```
Behaviour: levels = group list → (Channels: TC0…TC7 →) setting lines; extra lines: Sensors ends with `Calibrate I` (number editor for the meter's amps, 0–50, step 0.01, then `calibrate_current`), Power ends with `Reset learned` (dialog, CONFIRM = yes), top level ends with `Service mode` (returns `MenuExit::Service`). Line = label left, value right-aligned (`format`), list 7 lines below a title row, inverted highlight, scroll bar. Push on a Number opens the number editor (fast turn: ≥ 3 detents in one event → ×10 step), on a Choice/sensor a choice list (`choice_text`), on a Toggle flips it, on Text a character picker (rotate picks from `a-z A-Z 0-9 !#$%&*+-=?@_.`, push appends, CONFIRM stores, BACK deletes the last character or cancels when empty), on Info nothing. Push/CONFIRM stores through `MenuHost::change`; a refusal or `reboot` shows as a one-line message under the list until the next event. BACK cancels an editor without writing, goes up a level, and at the top returns `Closed`.
- [ ] **Step 1: Write failing tests** with a fake `MenuHost` over a real `Settings` + `Env`:
  - `menu_navigates_to_channel_setting`: open, Push (Channels), Rotate 2, Push (TC2), find Max temp by rotating, Push, Rotate +5, Push → `cfg.ch[2].max_c == 355`.
  - `menu_back_does_not_write`: same path, Rotate +5, BACK → value unchanged and the fake's `change` was never called.
  - `menu_refusal_shown`: `heating[1]` true, change TC1 Type → `cfg` unchanged, drawing contains the refusal (check `Menu` exposes `const char* message() const`).
  - `menu_toggle_and_choice`: Fitted flips with one Push; Type list picks `J`.
  - `menu_password_editor`: enter Network/Password, build `"abcdefgh"`, CONFIRM → `wifi_pass == "abcdefgh"`, message mentions reboot.
  - `menu_exit`: BACK at the top → `Closed`; selecting `Service mode` → `Service`.
- [ ] **Step 2: Run** host tests: fail (no `menu.h`).
- [ ] **Step 3: Implement**; add `menu_top`, `menu_channel`, `menu_edit_number`, `menu_choice`, `menu_password` frames to `render_screens`.
- [ ] **Step 4: Run** host tests: all passed; look at the rendered PNGs (`python3 tools/pbm_to_png.py`) for clipping.
- [ ] **Step 5: Commit** `Panel: settings menu built from the settings table`.

### Task 6: Panel wiring

**Files:** Modify `main/ui_task.cpp`.

- [ ] **Step 1:** An `AppMenuHost` forwards to Task 3's functions. Hotplate hold push opens the menu (the WifiInfo screen goes; Wi-Fi name and password are in Network). STOP screen: hold push opens the menu too; while the menu is active it is drawn instead of STOP and gets the events; the double-CONFIRM resume works only with the menu closed. Alarm popup stays on top of the menu. `MenuExit::Service` → `ServiceEnter` dialog over Home. Refusal text `"(console: ch N on)"` becomes `"(menu: Channels)"`. Update the file's header comment.
- [ ] **Step 2:** Build and flash.
- [ ] **Step 3:** Leave the on-panel check for the user (encoder needs hands): list it in the hand-over.
- [ ] **Step 4:** Console check that nothing regressed: `status` readings normal, `settings display` values, set `display.contrast 200` and back, no reboot.
- [ ] **Step 5: Commit** `Panel: hold push opens the settings menu`.

### Task 7: Web settings

**Files:** Modify `main/web.cpp`, `main/web/index.html`.

- [ ] **Step 1:** `GET /api/settings`: chunked JSON array, one object per Ref: `key, label, group, kind ("number"|"choice"|"toggle"|"text"|"info"), unit, min, max, step, dec, reboot, value` (format) and, for choices, `choices` (`choice_text` list) and `index`. `POST /api/set` with form body `key=..&value=..` (≤ 256 bytes, `url_decode`d) → `{"ok","msg","reboot"}` via `change_setting(set_text)`. `POST /api/action?name=reset_learned` and `name=calibrate&amps=X`. `/api/ch?set=` goes through the table (`ch.setpoint`); `/api/ch?enabled=` is removed. `max_uri_handlers = 12`.
- [ ] **Step 2:** Page: header gets `Hotplate | Settings` tabs. Settings view fetches `/api/settings` on opening and after each change (not every second), builds one `<details>` per group (`Channels/TCn` nested under Channels): number input (min/max/step), select, checkbox, password field + Save, read-only text; Calibrate (amps field + button) under Sensors; Reset learned (confirm) under Power. Each result shows next to its setting (red refusal, grey "after reboot"). The Details table loses its Fitted column.
- [ ] **Step 3:** Check with a scratch mock server (scratchpad, not the repo) serving the page and a canned `/api/settings` from the real table's keys; headless Chrome screenshot of both views; build firmware.
- [ ] **Step 4: Commit** `Web: settings view built from the settings table`.

### Task 8: Docs

**Files:** Modify `firmware/UI.md` (Main menu section matches what was built; hotplate hold push = menu; Open points), `firmware/README.md` (console commands, implementation status, bring-up steps' commands), `README.md` (root: `ch <n> cj …` → `set chN.cj …`, `cj top|bottom` → `set cj.top|cj.bottom`, "This unit" table commands).

- [ ] **Step 1:** Update; grep for `ch [0-9N<]\|cj top\|power gain\|wifi pass\|console: ` to find leftovers.
- [ ] **Step 2: Commit** `docs: settings menu, web settings and the new console commands`.
