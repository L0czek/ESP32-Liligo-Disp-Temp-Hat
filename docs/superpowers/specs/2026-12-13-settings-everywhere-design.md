# Settings everywhere: one table for panel, web and console

Date: 2026-12-13. Status: design, approved in conversation; not built.

## Why

Most of the hat's settings can only be changed over the serial console: thermocouple
type, max temperature, cold-junction reference, U7/U8 assignment, power budget, shunt
gain, Wi-Fi, display. The panel has no settings at all, and the web page has one ("Fitted").
That is what made the UI feel bad: you cannot set what you want without a laptop on the
UART header. `firmware/UI.md` planned a panel main menu for this; it was never built.

Goal: **every setting the firmware has can be viewed and changed from the panel, the web
page and the console, and the three can never disagree.**

## Goals

- One description of each setting, in one place in the firmware. Panel menu, web settings
  page and console are all generated from it.
- The panel is enough on its own: every setting reachable with encoder, push, CONFIRM, BACK.
- The web page gets a Settings section with the same groups and settings, editable with a
  keyboard (numbers, Wi-Fi password).
- Console: generic `get` / `set` / `settings`; adding a setting to the table makes it
  appear in all three without touching them.
- Safety rules unchanged: settings go through the same lock and save path as today;
  changes that would alter what a heating channel measures are refused.

## Non-goals

- No new settings that the firmware does not have today (no PID tuning, probe offsets,
  heater names, timers). The table makes adding them later cheap; that is a separate step.
- No restyling of the existing panel screens (hotplate, per-heater list, channel screen,
  service, alarm, STOP) beyond what the menu needs to fit in.
- No settings migration across settings-version bumps (the user does not need it).
- No authentication for the web page beyond the access point's WPA2 password.

## Anti-goals (would make it a failure even if it works)

- The three front ends showing different names, ranges or values for the same setting.
- A setting changeable in one place but not another (other than the deliberate actions
  listed below, which exist on panel and web both).
- Changing a channel's measurement (fitted, thermocouple type, cold-junction reference)
  while that channel is heating.
- A setting that is accepted, shown as changed, and not actually applied (for example
  Wi-Fi changes that only apply after a reboot must say so in every front end).

## Constraints

- ESP32, ESP-IDF v6.1.1; 128 × 64 monochrome SH1106 (21 × 8 characters in the main
  font); encoder + push + CONFIRM + BACK. BACK held 2 s is STOP everywhere and must keep
  working inside menus and editors.
- Settings today: one `Settings` blob in NVS (`main/app.h`, saved by `settings_save()`),
  plus Wi-Fi on/off and password in their own NVS keys (`main/web.cpp`). Both stay where
  they are; the table reaches them through accessors.
- All access to `g_cfg` / `g_live` under the existing `Guard` lock, never across I/O.
- The web server is the small esp_http_server in `main/web.cpp` with one embedded
  `index.html`; no external assets (the AP has no internet).
- The UI never writes relays; settings changes go through the same functions as today.

## Approaches considered

- **A. Settings on the panel only; web stays a remote control.** Least work. Rejected:
  typing Wi-Fi passwords and several channel settings with an encoder is painful, and the
  web page would stay as limited as it is.
- **B. One settings table; panel menu, web settings and console generated from it.**
  **Chosen.** More work up front (table, generic editors, a JSON API, a web form
  renderer); afterwards a new setting is one table entry and the front ends cannot drift.
- **C. Rich settings on the web, minimal panel.** Rejected: contradicts the goal that the
  panel is enough on its own.

## Decided

**The table.** Each entry: key (`ch2.tc_type`, `power.supply_w`), label (fits the panel:
≤ 12 characters), group path (`Channels/TC2`, `Power`, …), type (number with unit, min,
max, step and display decimals; choice from a fixed list; choice from a live list; on/off;
text with length limits), where it is stored (accessor get/set), whether it applies now or
after a reboot, and whether it is refused while its channel heats. Per-channel settings
are one entry each, expanded for channels 0–7.

**Settings in the table (today's console-only settings, nothing new):**

| Group | Settings |
|---|---|
| Channels / TCn | fitted; thermocouple type (B E J K N R S T); setpoint; max temperature; hysteresis; manual duty; cold-junction reference (board / internal / one DS18B20 found on the bus) |
| Sensors | U7 (top) and U8 (bottom): choice from the DS18B20s found; current gain (INA226) |
| Power | supply rating; usable fraction; logic reserve; heater rating; surge factor; start interval; learned cold/hot power per heater (shown; "reset learned" action) |
| Safety | reading stale limit; runaway time; runaway minimum rise; service-mode time limit; relay minimum switch time; Manual-mode window |
| Network | Wi-Fi on/off; Wi-Fi password (8–63 characters); SSID and clients shown (read-only) |
| Display | contrast; sleep timeout (0 = never); rotate 180° |

U7 and U8 keep a "none" choice: with both unassigned the measure task picks them by itself,
as today. Live-list choices (U7/U8, probe per channel) show each sensor as its short ROM ID and
current temperature, e.g. `…0328 25.1°C`. U7/U8 cannot be chosen as a channel's probe
and a channel's probe cannot be chosen as U7/U8 (rules from the console today).

**Ranges: raw, not safety limits** (user's decision). A number's range only keeps it
meaningful and gives the encoder an end: no negative times, powers or fractions; temperatures
0–1800 °C (type B's top); the Wi-Fi password 8–63 characters (WPA2). There are no ranges
chosen to keep a protection on: 0 is allowed wherever the type allows it and does what the
code does with it today (sleep 0 = never; a runaway time or stale limit of 0 is the user's
responsibility). A setpoint above its channel's max temperature is refused, as today.

**Refused while heating.** Fitted, thermocouple type and cold-junction reference are
refused while that channel heats (mode not OFF, or switched on in service mode). Changing
U7 or U8 changes what every board-referenced channel measures, so it is refused while any
channel whose reference is "board" heats. The front end names the channels ("stop TC0,
TC2 first"). Everything else applies immediately, except the Wi-Fi settings, which apply
after a reboot and say so.

**Actions** (not plain settings, built by hand, on panel and web): reset learned heater
powers; calibrate current gain against a meter (enter the meter's reading, gain is
computed). Service mode is not on the web (*my call*): switching heaters by hand without
control stays on the panel, as `web.cpp` already decides; on the panel it stays on Home
hold push and is also added to the menu.

**Panel.**
- Holding push on the hotplate screen opens the main menu. (Today it shows Wi-Fi name and
  password; that moves into the menu under Network.) Holding push on Home still enters
  service mode.
- Main menu: the groups as a scrolling list (7 lines visible, inverted highlight, scroll
  bar). Rotate moves, push enters, BACK goes up one level; BACK at the top returns to the
  screen the menu was opened from.
- A setting line shows label and value. Push starts editing: numbers with the number
  editor from UI.md (value inverted, rotate by step, fast turning ×10, push/CONFIRM
  stores, BACK restores); choices as a short list; on/off toggles on push.
- Wi-Fi password on the panel: a character-picker editor (rotate picks a character, push
  appends, CONFIRM stores, BACK deletes the last character / cancels when empty). Slow,
  but it keeps the rule that every setting is reachable from the panel.
- Values are written to NVS on store, not per detent (as today).
- During STOP the menu can be opened (hold push on the STOP screen) and settings edited
  (*my call*: with every heater off it is the safest time to change them). BACK held 2 s
  stays STOP in every menu and editor.

**Web.**
- A Settings view next to the existing hotplate view, with the same groups (collapsible
  sections; channels as one section with TC0–TC7 inside).
- The page asks the firmware for the table and the current values and builds the forms
  from them; no setting is hard-coded in the HTML. Edits are sent one setting at a time;
  a refusal (range, "stop TC2 first") is shown next to that setting.
- The existing hotplate view and STOP button stay as they are.

**Console.**
- `settings [group]`: list keys, values and units. `get <key>`, `set <key> <value>`.
- The old setting forms go away: `ch <n> on|off|set|max|hyst|pct|type|cj`, `power <key>`,
  `wifi on|off|pass`, `cj top|bottom|clear`. No aliases (one-off board, no scripts).
- Commands that do something stay: `status`, `i2cscan`, `ow`, `relay N pulse`, `stop`,
  `resume`, `ack`, `all set|auto|stop`, `ch <n> auto|man|stop` (heating mode is an
  operation, not a setting), `power` (show only), `wifi` (show only).

**Docs.** `firmware/UI.md` (menu section rewritten to match), firmware README (console
commands), README bring-up steps that use the old console forms.

## Left to the builder

- The C++ shape of the table (struct array, accessors, how per-channel entries expand)
  and the JSON format of the table and values for the web.
- Exact panel layout of the menu and editors within the UI.md grid and font.
- Which settings show in which order within a group; labels within the 12-character limit.
- HTTP endpoints for the table, values and setting changes (the existing `/api/*` style).
- How the web page lays out the forms (it must stay one embedded file, no external assets).
- Host tests for the table (ranges, refusals, live-list rules) and screen renders of the
  menu and editors with `render_screens`.
