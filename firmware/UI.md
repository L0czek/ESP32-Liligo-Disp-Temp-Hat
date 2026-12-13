# Front-panel UI

The user interface on the front panel: the 1.3" SH1106 OLED module plugged into J10,
lying flat past the hat's lower edge (see `../README.md`, "J10: front panel"). The
controller must be fully usable from this panel alone; Wi-Fi is optional.

## Hardware

| Item | Detail | How firmware reads it |
|---|---|---|
| Display | SH1106, 128 × 64, monochrome, I²C `0x3C` | 1 KB framebuffer, flushed as 8 pages of 128 bytes. SH1106 RAM is 132 columns wide: visible area starts at column 2. |
| Encoder rotate | ENCODER_A IO34, ENCODER_B IO35 | PCNT quadrature counter with glitch filter. EC11: 4 counts per detent, so one "step" = 4 counts. |
| Encoder push (PSH) | IO39 | **Polled every 5 ms**, debounced (no edge IRQ: IO39 erratum). |
| CONFIRM (CON) | PCF8574A P4 | Read on the IO26 expander interrupt, plus a 50 ms poll as backup; debounced. |
| BACK (BAK) | PCF8574A P5 | Same as CONFIRM. |

The panel's RC filters (10 kΩ / 100 nF) already smooth contact bounce; a 20 ms software
debounce on top is enough.

Orientation: the README places the panel so it reads the right way up from the
T-Relay's power-input end. A "Rotate 180°" setting is still provided (SH1106 segment
remap + COM scan direction), for a panel on a cable or in an enclosure.

## Input events

The input layer turns raw signals into events. Screens only ever see events.

| Event | Source |
|---|---|
| `Rotate(n)` | Encoder, n detents (signed). Acceleration: ≥ 4 detents within 100 ms → ×10 in number editors. |
| `Push` / `PushLong` | Encoder push, short / held ≥ 0.8 s |
| `Confirm` | CON short |
| `Back` / `BackLong` | BAK short / held ≥ 2 s |

### Global meaning of the keys

| Key | Meaning everywhere |
|---|---|
| Rotate | Move cursor, or change the value being edited |
| Push | Select / start editing / accept the edited value |
| CONFIRM | On a screen: **Diagnostics** (5a). In a dialog or the menu: accept, "yes" |
| BACK | Cancel the edit, go up one level, "no" in a dialog |
| **BACK held 2 s** | **STOP: all heaters off, from any screen.** Never needs confirmation. |
| Push held | **Settings, everywhere**: the menu opens at what you are looking at (5) |

STOP latches: heaters stay off until the user chooses **Resume** on the STOP screen
(CONFIRM), which needs a second CONFIRM ("Resume heating? CON = yes"). The safety
supervisor implements STOP; the UI only sends the request.

## Layout grid

Main font 6 × 8 px (21 columns × 8 rows), big font 12 × 16 or 16 × 24 for the detail
screen's temperature. Mockups below are on the 21-column grid; `▌` stands for an
inverted (highlighted) cell, `■` for heater on, `!` for a fault.

Status bar (top 8 px, every screen except dialogs and STOP):

```
14:02 178W 24.1V W   
```

total heater power (INA226; inverted when above 90 % of the budget) · supply voltage after the shunt · `W` Wi-Fi linked: a phone on the
access point, or an address from the home network (blank otherwise). Clock only when time is
known (NTP); otherwise uptime.

## Screens

### 1. Home: all channels

```
14:02 178W 24.1V W   
─────────────────────
▌0  182■180▐ 4   ---  
 1   65+ 70  5    21  
 2 OPEN  !   6   OFF  
 3  178■180  7   OFF  
```

One tile per thermocouple channel `TCn`: channel number, measured temperature (°C,
integer), `■` if its relay is on now, `+` if it wants heat but is **waiting for the power
budget** (see the power manager in `README.md`), setpoint. Channel n's heater is always
relay K(n+1), counted from the top, the same order as the terminals. Special values: `---` channel disabled,
`OPEN` thermocouple open, `!` other fault, `OFF` channel enabled but heating off (temperature
still shown when room allows).

- Rotate: move the highlight over the 8 tiles.
- Push: open **Channel** screen for the highlighted channel.
- BACK: back to **All heaters**, the main screen (one setpoint for the whole object).
- Push held: the menu at **Channels**, on the highlighted heater. CONFIRM: Diagnostics.

### 2. Channel

```
TC0  K1         AUTO  
                      
     182.4 °C         (big font)
                      
Set ▌180▐  Out  35% ■ 
P 146W  CJ 31.2b 60s  
```

Lines: channel and its relay, mode (`OFF` / `AUTO` / `MAN`); big temperature with one
decimal; setpoint, controller output (duty in the current window), relay state; this
heater's present power (its share of the INA226 total), cold-junction temperature used, window length. A fault replaces
the big number with its text (`OPEN`, `SHORT GND`, `OVER LIMIT`, `STALE`).
While the heater waits for the power budget, the relay mark is `+` and the bottom
line reads `waiting: 2nd in queue`.

- Rotate: move the cursor over the editable fields: **Set**, **Mode**, (in `MAN`) **Out**.
- Push: edit the field; Rotate changes it; Push or CONFIRM stores it; BACK cancels.
  Setpoint changes take effect only on store, never while turning.
- Mode change to `AUTO` or `MAN` asks "Heat TC0 (K1)? CON = yes".
- BACK: Home.
- Push held: this heater's settings page (Fitted, Type, Max temp, Cold junct., …: the same
  page as in the menu). CONFIRM: Diagnostics. The bottom line says `CON:diag hold:menu`.

### 3. Alarm popup

Shown over any screen when a new alarm is raised (and at boot for latched alarms):

```
┌───────────────────┐
│ ALARM  TC2        │
│ Thermocouple OPEN │
│ Heater K3 is OFF  │
│any key: OK        │
└───────────────────┘
```

- **Any key** (push, CONFIRM, BACK) acknowledges it. A key within 0.6 s of the popup
  appearing is ignored: it was meant for the screen underneath. Holding BACK is still STOP.
  The heater stays off until the cause is gone **and** the user switches the channel back
  on; the tile keeps showing the cause (`OPEN`) for as long as it lasts.
- There is no "hide": the popup stays until acknowledged, here or on the web page / console
  (the popup then closes by itself). The alarms are one list (`core::AlarmList`); the web
  page lists them with Ack / Ack all, the console with `alarms` and `ack [id]`.
- Wakes the display from sleep. Several alarms: one popup at a time, oldest first (at most
  8 kept; past that the oldest drops out). The LED blinks fast while any is unacknowledged.
- Power alarms: "OVERLOAD 512 W, K5 turned off" (budget exceeded, rule 7 of the power
  manager) and "Supply sagging 21.6 V" (supply current-limiting).
- A welded-relay alarm ("K3 stuck ON: power with relay off") cannot be cleared by the
  firmware; the popup says to cut the 24 V supply.

### 4. STOP

```
                      
   ■■  ALL HEATERS ■■  
   ■■     OFF      ■■  
                      
  CON = resume        
```

Full-screen, inverted border. Shown while STOP is latched. Only CONFIRM (twice) leaves it;
navigating away is not possible, but Push held opens the menu, and every setting can be
changed there (nothing heats during STOP).

### 3a. All heaters (main screen)

All eight heaters heat **one object**, so the panel works like a stove knob. It starts here.

```
▌HEATING▐  312W [████░]     state: OFF / HEATING / READY (±3 °C) / HOT (>50 °C, blinks);
                              power, then a bar of it over the budget (full = budget)
─────────────────────
       151 °C                 average of the fitted probes
     SET 180 °C               inverted while being turned (not stored yet)
[██████████████░░░░]          from ambient (U7/U8) to the setpoint; hidden without U7/U8
     push:stop  hold:menu
```

- **Turn**: setpoint for every heater, 1 °C per detent, 10 °C when turned fast. It is
  stored 1.5 s after you stop turning (each channel clamped to its own max).
- **Push**: start / stop heating. Nothing to confirm; push again stops.
- **BACK**: per-heater list (Home); BACK there returns.
- **Hold push** (keep the knob pressed, 0.8 s): the settings menu (5). Wi-Fi mode, address
  and passwords are under Network.
- **CONFIRM**: Diagnostics (5a). The footer shows the hold, which is harder to guess.
- `HOT` warns that a heater is above 50 °C even when switched off.
- Each heater still regulates on its own thermocouple, so cold spots get more heat; the
  power manager still starts them one at a time.

Web page (`http://hat.local/`, or the IP under Network), Heaters tab: this screen and the
heater list at once. The top shows the same state, average, setpoint, Start / Stop and the
power with its bar against the budget, plus a scale from room temperature (U7/U8) to the
setpoint with every heater marked on it. Below, the heater list: K1–K4 and K5–K8 in two
columns, each row the tile's temperature, setpoint and state; a click opens the heater's own
screen (setpoint, Off / Auto / Manual, manual duty, output, power, cold junction). Heating a
single heater asks twice, as CONFIRM does on the panel; STOP is the round button top right.
Console: `all set <C>`, `all auto`, `all stop`.

### 4a. Service mode

For testing heaters, relays and probes by hand. **Enter:** the last line of the settings
menu (5) → dialog "SERVICE MODE … All go OFF" → CONFIRM. Only from there: a hold on a
screen always means settings, never something that switches heaters off.

```
▌SERVICE▐  6.84A  24.1V
─────────────────────
 K1    182 ON │K5    23 --
▌K2     65 Q1▐│K6    21 --
 K3   OPEN -- │K7   250 --
 K4    178 ON │K8   250 --
```

- Header: **total heater current** (INA226) and supply voltage.
- One tile per heater K1–K8 (same position as on Home): the **temperature of its
  thermocouple** (TC0–TC7; every channel is measured in service mode, enabled or not),
  or the fault text, then the state: `ON` relay closed, `Qn` switched on but n-th in the
  power queue, `--` off.
- Rotate: select a heater. Push or CONFIRM: switch it on / off. BACK: leave service mode
  (every heater switched on here goes off).
- On entry every channel goes to mode OFF; automatic control is suspended until exit.
- Still enforced: the power manager (budget, one start at a time), STOP, max temperature,
  runaway (with a valid reading), and **a 120 s limit**: a heater switched on by hand
  goes off by itself after 120 s (alarm "Service time limit"). A ceramic heater without
  its probe burns out; switch it on again if needed.
- The display does not dim or sleep in service mode.

### 5. Main menu (settings)

Every setting the firmware has, built from the settings table (`core/setting_table.h`):
the web page's Settings tab and the console (`settings`, `get`, `set`) show the same
settings with the same names, ranges and rules. **Open:** hold push, on any screen. It
opens at what you are looking at: the top from the main screen or the STOP screen (all heaters
are off then: the safest time to change settings), Channels on the highlighted heater from
the heater list, that heater's page from a heater's screen. BACK at the level it opened at
closes it, back on the screen you came from. Screens are for running (setpoint, start /
stop, mode); the menu is for what is set once.

```
▌SETTINGS            ▐    title row, inverted
▌Heater list         ▐    highlighted line inverted: opens the heater list (1); BACK there = main screen
 Diagnostics              opens the diagnostics pages (5a); the same order as the web page's tabs
 Channels           >     7 lines visible, scroll bar on the right edge when longer
 Sensors            >
 Power              >
 Safety             >
 Network            >
 Display            >
 Service mode
```

Rotate moves (stops at the ends), Push or CONFIRM enters / edits, BACK goes up one level
and closes the menu from the top. **Hold push on a setting**: what it does, the same description as
the web page and the console's `get` (word-wrapped, 7 lines; Rotate scrolls a longer one,
any key closes it, nothing is changed). On a group or channel line a hold does nothing. A line is the label on the left and the value on the
right (`Max temp   350C`).

- **Channels** → `TC0 (K1)` … `TC7 (K8)` → Fitted, Type (B E J K N R S T), Setpoint,
  Max temp, Hysteresis, Manual duty, Cold junct. (board / internal / a DS18B20 by id),
  Cold peak and Hot power (learned, shown only).
- **Sensors**: U7 (top), U8 (bottom) (none, or a DS18B20 by id), Current gain,
  **Calibrate I** (enter the meter's reading with current flowing; the gain is corrected).
- **Power**: Supply, Usable, Reserve, Heater rated, Surge, Start every, Budget (shown),
  **Reset learned** (CON = yes).
- **Safety**: Stale after, Runaway time, Runaway rise, Service max, Min switch,
  Man. window.
- **Network**: Wi-Fi on/off; Mode (`ap`: its own access point, `client`: join the home
  network); IP (shown: the address, or why there is none, e.g. "network not found",
  "wrong password"); Hostname (the page is at `http://<hostname>.local/`, default `hat`);
  Home network and Home passwd (client mode; empty password = open network);
  AP password, AP name and AP clients (access point mode). Everything applies after a
  reboot, and the menu says so. A client that cannot connect keeps retrying; there is no
  automatic fallback: set Mode back to `ap` here and reboot.
- **Display**: Contrast, Sleep after (0 = never), Rotate 180.
- **Service mode**: asks first (refused during STOP). The only way in.

Editing, by kind:
- Number: the number editor (6).
- Choice: the list of choices replaces the screen; DS18B20s show as their 6-digit id and
  temperature (`755a03 25.1C`, `--` when not on the bus). Push / CONFIRM picks, BACK
  cancels.
- Yes/no: Push flips it.
- Text (passwords, network name, hostname): shows the current value until the first
  character is typed (CONFIRM before that keeps it: clear a value from the web page or
  `set <key> ""`); then a character picker: rotate picks a character, push appends it, BACK
  deletes the last one (on an empty field it cancels), CONFIRM stores.

**Refusals.** Ranges are raw (they keep a value meaningful, not a protection on). What a
heating channel measures cannot change under it: Fitted, Type and Cold junct. are refused
while that channel heats, U7/U8 while any board-referenced channel heats (during STOP
nothing heats, so nothing is refused; a channel unmarked as fitted stays off after
resume). While U7/U8 are unassigned, moving a channel's probe onto or off a DS18B20 counts
as a U7/U8 change. During STOP the menu's bottom line says so. The reason
("stop TC2 first") shows on the bottom line until the next input. BACK held 2 s is STOP
in every menu and editor; alarm popups come on top of the menu.

### 5a. Diagnostics

Read-only pages of what the sensors and chips report, live. **Open:** CONFIRM on the
main screen, the heater list or a heater's screen (BACK returns there), or the second line of
the menu (BACK returns to the menu). Rotate turns the pages; the title row shows `1/2`.
Only what no other screen shows: each thermocouple's reading is on the heater list, its
cold junction on its heater screen (`CJ 22.4b`: b = between U7 and U8, p = a probe,
`CJ int` = the MAX31856's own sensor).

```
1-Wire: 2 found  1/2      every DS18B20: short id, temperature, role, failed reads
755449  22.3 U8  ok       role: U7, U8, cN (cold-junction probe for TCn; cN+ for several), -
755a03  23.2 U7  e3       eN: N reads failed since boot (CRC, no answer)

Power & chips    2/2      supply V / A / W; INA226, MAX31856, PCF8574, OLED answering; IP
```

The web page has the same as its Diagnostics tab; the console has `ow` and `status`.

### 6. Number editor

Inline in the list or on the channel screen: the value is inverted and Rotate changes it
by the setting's step (setpoint 1 °C, hysteresis 0.5 °C, …), ten steps at a time when
turned fast (3 or more detents at once). Limits are the setting's range; the table's rules
(setpoint ≤ that channel's max temperature) are checked on store. Push / CONFIRM stores,
BACK writes nothing. Settings are written to NVS on store, not on every detent.

## Display care (OLED burn-in)

- After 60 s without input: contrast down to minimum.
- After the sleep timeout (default 10 min, configurable, "never" allowed): display off.
- Every minute: shift the whole image by one pixel in a small circle (Home has a 1-px
  margin for this).
- The first event after sleep only wakes the display and is not acted on. BACK held 2 s
  (STOP) works even while asleep.
- New alarms always wake the display.

## Software structure

- `ui/input`: PCNT + button sampling → event queue. Runs in its own small task (5 ms tick).
- `ui/screens`: a stack of screens, each with `on_event(event)` and `draw(framebuffer)`.
  Popups (alarm, dialog) are pushed on top.
- `ui/widgets`: status bar, list with scroll bar, tile, number editor, dialog, QR code.
- `gfx`: framebuffer, lines/rectangles, inversion, bitmap fonts (6 × 8 and one big digit
  font), XBM icons (heater, Wi-Fi, alarm).
- `drv/sh1106`: init, contrast, rotation, page flush.
- **The UI never writes relays or settings directly.** It sends requests (set setpoint,
  set mode, STOP, resume, acknowledge alarm) to the control task, which checks them
  against the safety rules and replies. The UI reads a copy of the sensor/controller
  snapshot each frame.
- Redraw: immediately after any event, otherwise 4 Hz. Flush page by page, taking the I²C
  mutex per page, so the measure task's PCF8574 / INA226 transactions are never delayed
  by more than one page (~3 ms at 400 kHz).
- **Host simulator**: the screens and `gfx` have no hardware dependency. Build them on the
  PC with a window that shows the 128 × 64 framebuffer scaled up and maps keyboard keys
  to events (arrows = rotate, Enter = push, C = confirm, Backspace = back). Develop and
  review the UI there before it runs on the board; also produce PNG screenshots for this
  document.

## Phase plan for the UI

1. SH1106 driver, framebuffer, fonts; "hello" + test pattern; check orientation and the
   column-2 offset on the real panel.
2. Input layer: encoder counts and all three keys on a debug screen (shows raw counts and
   key states). Check no missed or double steps when turning fast.
3. Host simulator with the screen stack.
4. Home, Channel, STOP, alarm popup (needed before heaters are ever switched by firmware).
5. Menu tree and number editor, wired to settings. Done: built from the settings table.
6. Burn-in care, QR code, polish; screenshots into this file.

## Open points

- Does the panel's encoder give 4 counts per detent (typical EC11) or 2? Check on the
  real part; it is one constant.
- Channel names (e.g. "Smoke", "Top") would need text entry with the encoder; left out for
  now, could be set over Wi-Fi later.
- Units: °C only, unless °F is wanted.
