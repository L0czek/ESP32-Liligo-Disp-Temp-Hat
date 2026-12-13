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
| CONFIRM | Accept, acknowledge an alarm, "yes" in a dialog |
| BACK | Cancel the edit, go up one level, "no" in a dialog |
| **BACK held 2 s** | **STOP: all heaters off, from any screen.** Never needs confirmation. |
| Push held | From Home: open the main menu |

STOP latches: heaters stay off until the user chooses **Resume** on the STOP screen
(CONFIRM), which needs a second CONFIRM ("Resume heating? CON = yes"). The safety
supervisor implements STOP; the UI only sends the request.

## Layout grid

Main font 6 × 8 px (21 columns × 8 rows), big font 12 × 16 or 16 × 24 for the detail
screen's temperature. Mockups below are on the 21-column grid; `▌` stands for an
inverted (highlighted) cell, `■` for heater on, `!` for a fault.

Status bar (top 8 px, every screen except dialogs and STOP):

```
14:02 178W 24.1V W !2
```

total heater power (INA226; inverted when above 90 % of the budget) · supply voltage after the shunt · `W` Wi-Fi connected (blank if off,
blinking if connecting) · `!n` number of unacknowledged alarms. Clock only when time is
known (NTP); otherwise uptime.

## Screens

### 1. Home: all channels

```
14:02 178W 24.1V W !2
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
- CONFIRM or BACK: back to **All heaters**, the main screen (one setpoint for the whole object).
- Push held: **Main menu**.
- Tiles with a fault blink (1 Hz) until acknowledged.

### 2. Channel

```
TC0  K1         AUTO  
                      
     182.4 °C         (big font)
                      
Set ▌180▐  Out  35% ■ 
P 146W  CJ 31.2  60s  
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
- Push held: **Channel settings** for this channel (same page as in the menu).

### 3. Alarm popup

Shown over any screen when a new alarm is raised (and at boot for latched alarms):

```
┌───────────────────┐
│ ALARM  TC2        │
│ Thermocouple OPEN │
│ Heater K3 is OFF  │
│ CON=ack  BACK=hide│
└───────────────────┘
```

- CONFIRM acknowledges: the alarm stops blinking. The heater stays off until the cause is
  gone **and** the user switches the channel back on.
- BACK hides the popup; the alarm stays unacknowledged (`!n` in the status bar).
- Wakes the display from sleep. Several alarms: one popup per alarm, newest first.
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
navigating away is not possible, but Push held still opens the menu (read-only) so values
can be inspected.

### 3a. Hotplate (main screen)

All eight heaters heat **one plate**, so the panel works like a stove knob. It starts here.

```
▌HEATING▐            312W     state: OFF / HEATING / READY (±3 °C) / HOT (>50 °C, blinks)
─────────────────────
       151 °C                 plate = average of the fitted probes
     SET 180 °C               inverted while being turned (not stored yet)
[██████████████░░░░]          progress towards the setpoint
     push: stop
```

- **Turn**: setpoint for every heater, 1 °C per detent, 10 °C when turned fast. It is
  stored 1.5 s after you stop turning (each channel clamped to its own max).
- **Push** (or CONFIRM): start / stop heating. Nothing to confirm; push again stops.
- **BACK**: per-heater list (Home); BACK there returns.
- **Hold push**: Wi-Fi name and password.
- `HOT` warns that the plate is above 50 °C even when switched off.
- Each heater still regulates on its own thermocouple, so cold spots get more heat; the
  power manager still starts them one at a time.

Web page (`http://192.168.4.1/`): the same view, with a setpoint field, a big Start/Stop
button and STOP; the per-heater table is folded under "Details".
Console: `all set <C>`, `all auto`, `all stop`.

### 4a. Service mode

For testing heaters, relays and probes by hand. **Enter:** on Home, hold the encoder
push (0.8 s) → dialog "SERVICE MODE … All go OFF" → CONFIRM. Later it will also be in
the main menu under System.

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

### 5. Main menu

Scrolling list, 7 lines visible, highlighted line inverted, scroll bar on the right
edge. Rotate moves, Push enters, BACK goes up.

```
Channels            ▸
Relays & heaters    ▸
Power supply        ▸
Sensors             ▸
Alarms log          ▸
Network             ▸
System              ▸
```

Menu tree:

- **Channels** → `TC0` … `TC7` → per channel:
  - Enabled (yes/no), Thermocouple type (B, E, J, K, N, R, S, T), Mode, Setpoint, Max temperature (hard limit → alarm + heater off),
    Control (PID / on-off), Kp, Ki, Kd, Window (s), Hysteresis (on-off mode),
    Offset (°C calibration).
- **Relays & heaters** (relay K(n+1) belongs to TCn; fixed)
  - Per relay: learned cold peak and hot power (e.g. `K3 cold 231W hot 148W`),
    "Test relay" (pulses the relay 1 s, only with the channel
    off, asks for confirmation).
  - "Relearn heaters": needs all heaters cold (off ≥ 10 min, or confirm), then starts
    each enabled heater alone for 60 s and shows peak, power after 1/10/60 s and hot
    power. Warns if a cold peak exceeds the relay's 10 A.
- **Power supply**
  - Live: total power, budget, supply voltage, queue (which heaters are waiting).
  - Supply rating (500 W), usable fraction (90 %), logic reserve (10 W), resulting
    budget (read-only), start interval (2 s), assumed cold power for unlearned heaters
    (240 W), surge factor (2.0).
- **Sensors**
  - Cold junction per channel: board (U7/U8) / a J12 probe / internal; U7 and U8 status
    and temperature. No fallback: a missing reference shows NO CJ.
  - 1-Wire scan: lists ROM IDs found on J12 and on board; assign which is U7 (row top)
    and U8 (row bottom); external probes shown with their temperature.
  - Current sensor: live shunt voltage, current, bus voltage; "Calibrate gain" (enter the
    reading of a reference meter).
- **Alarms log**: last 32 alarms (time, channel, cause, acknowledged), kept in RAM and the
  last 8 in NVS.
- **Network**: Wi-Fi on/off, status, IP address, "Set up Wi-Fi" (starts provisioning and
  shows a **QR code** for the access point on the display), MQTT on/off and status.
- **System**: Display (contrast, sleep timeout, rotate 180°), firmware version and build,
  uptime, reboot, factory reset (double confirmation).

### 6. Number editor

Inline in the list or on the channel screen: the value is inverted and Rotate changes it
by the field's step (setpoint 1 °C, Kp 0.1, …) with acceleration ×10. Limits are enforced
per field (setpoint ≤ that channel's max temperature, etc.). Push / CONFIRM stores,
BACK restores the old value. Settings are written to NVS on store, not on every detent.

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
5. Menu tree and number editor, wired to settings.
6. Burn-in care, QR code, polish; screenshots into this file.

## Open points

- Does the panel's encoder give 4 counts per detent (typical EC11) or 2? Check on the
  real part; it is one constant.
- Channel names (e.g. "Smoke", "Top") would need text entry with the encoder; left out for
  now, could be set over Wi-Fi later.
- Units: °C only, unless °F is wanted.
