# Firmware: T-Relay-8 + Disp-Temp hat

Status (2026-12-13): **first implementation, builds, not yet run on hardware.** See
"Implementation status" and "Building and flashing" at the end. The sections before them
are the design.

The firmware runs on the LilyGO T-Relay-8's ESP32 (module **ESP32-WROVER-B**: dual core,
4 MB+ flash, 8 MB PSRAM, per the vendor schematic in `../docs/ic/`). It drives the
T-Relay's 8 relays and everything on the hat: 8 thermocouple channels, heater current,
1-Wire, and the front panel. Pin and part facts come from `../README.md`. Where this
file and the README disagree, the README is right.

## 1. Technology choice

Constraint: **no Arduino, no PlatformIO.** That leaves Espressif's own SDK (ESP-IDF),
MicroPython, or Rust. ESPHome is out too: it is built on Arduino or IDF through its own
PlatformIO-based build.

### Candidates

| | MicroPython | **ESP-IDF, C++ (or C)** | Rust (`esp-idf-svc` or bare-metal `esp-hal`) |
|---|---|---|---|
| Bring-up (poking a new board) | **Best**: REPL, no compile | Fair: `esp_console` command shell | Fair |
| Thermocouple mux scheme (switch channel, wait 1–2 ms, one-shot, CJ override) | Easy | Easy | Easy |
| Encoder on input-only IO34/35 | IRQ in Python, can miss steps under GC | **Hardware PCNT** with glitch filter (`driver/pulse_cnt.h`) | PCNT via HAL |
| Safety (heaters, 450 W) | Weak: an uncaught exception or `MemoryError` stops the loop with relays as they were; GC pauses | **Strong**: static memory, task watchdog per task, panic handler | Strongest language, but young ecosystem on the classic ESP32 (Xtensa needs Espressif's forked toolchain) |
| Wi-Fi, OTA, remote UI | Manual; OTA is awkward | **First-class**: `esp_https_ota`, `esp_http_server`, `mqtt`, NVS, provisioning | Via `esp-idf-svc` wrappers |
| Drivers for these parts | Community, mixed quality | 1-Wire/DS18B20 from Espressif's component registry; the rest are small chips, written in-house | Crates for most: `sh1106`, `pcf857x`, `ina226`, `onewire` (DS18B20); `max31856` crate is a 2021 0.0.1 on embedded-hal 0.2, so that one is in-house |
| Vendor support, docs, examples | Good | **Best** (it is Espressif's SDK) | Good, smaller |

### Recommendation

**ESP-IDF, written in C++17, built with `idf.py` (CMake + Ninja).** Use Espressif's own
drivers and components directly:

| Need | IDF piece |
|---|---|
| SPI to MAX31856 | `driver/spi_master.h` (SPI2/HSPI on its native pins) |
| I²C to PCF8574A, INA226, SH1106 | `driver/i2c_master.h` (new master driver) |
| 1-Wire + DS18B20 | registry components `espressif/onewire_bus` + `espressif/ds18b20` (RMT-based) |
| Encoder | `driver/pulse_cnt.h` (PCNT, quadrature, glitch filter) |
| Watchdog, tasks | FreeRTOS + `esp_task_wdt.h` |
| Settings | NVS (`nvs_flash`) |
| Serial shell | `esp_console` |
| OTA, web, MQTT | `esp_https_ota`, `esp_http_server`, `mqtt` (Phase 7) |
| Tests | Unity; pure-logic modules also built for the IDF `linux` host target |

Written in-house (each is a few hundred lines at most): MAX31856, PCF8574A, INA226,
SH1106 (1 KB framebuffer, page writes, column offset 2: it is *not* the SSD1306 driver
that `esp_lcd` ships) plus a small bitmap font and menu. LVGL on `esp_lcd` would also
work but is heavy for 128×64 mono.

Why not MicroPython as the product: it would *work*, since nothing here needs speed
(a full thermocouple sweep takes ~1.6 s). The problem is that this firmware switches
heaters. The failure mode that matters is "control loop dies, relay stays on", and
MicroPython makes that easier to hit (runtime exceptions, heap fragmentation, GC
stalls) and harder to rule out. With the WROVER's PSRAM, memory would be fine; robustness
is the issue.

Rust is a real alternative (see the table): `esp-hal` 1.x is Espressif-backed and
covers the classic ESP32, and crates exist for most chips here. Two routes: `esp-idf-svc`
(Rust `std` on top of ESP-IDF: mature Wi-Fi, OTA, NVS) or bare-metal `esp-hal` + Embassy
(Wi-Fi via `esp-radio`, not yet stable; PCNT behind the `unstable` feature). The classic
ESP32 is Xtensa, so it needs Espressif's forked toolchain (`espup`). Pick it if you want
Rust; the architecture below is the same either way.

Toolchain notes:
- Pin one ESP-IDF release (latest stable at setup time) for the whole project: either
  the `espressif/idf:<version>` Docker image or a fixed checkout via `install.sh`/EIM.
  Record the version in this file and in CI.
- Managed components are declared in `main/idf_component.yml`; the generated
  `dependencies.lock` is committed so builds are reproducible.
- Flash with `idf.py -p /dev/ttyACM0 flash monitor` through the T-U2T programmer.
- **MicroPython stays useful for Phase 0 only** (optional): a few REPL scripts to check
  each chip on the first built board before any C++ exists. Throw-away, not maintained.

## 2. Hardware facts the firmware depends on

| Function | Pins / bus | Notes |
|---|---|---|
| Relays K1–K8 (top to bottom) | IO33, IO32, IO13, IO12, IO21, IO19, IO18, IO5 | See "Channel ↔ relay" below. Active high (vendor ESPHome config). **IO12 and IO5 are strapping pins**: set all relay pins low as the very first thing in `app_main()` (better: hold them low from the 2nd-stage bootloader hook); expect possible relay chatter during reset (check on the bench). |
| Red LED | IO25 | Heartbeat / fault indicator |
| SPI (MAX31856) | SCK IO14, MISO IO2, MOSI IO15, CS IO4 | HSPI native pins. SPI mode 1 (check datasheet). R13 holds CS high during boot. |
| I²C | SDA IO27, SCL IO23 | 400 kHz. Devices: PCF8574A `0x38`, INA226 `0x40`, SH1106 `0x3C`. |
| PCF8574A | P0–P2 mux address, P3 mux enable (low = on), P4 CONFIRM, P5 BACK, P6 DRDY, P7 FAULT | Quasi-bidirectional: **every write must keep P4–P7 high**, or the inputs are lost. |
| Expander interrupt | IO26 (R3 pull-up) | Falls on any input change (buttons, DRDY, FAULT). Read the port to clear. |
| 1-Wire | IO22 | U7, U8 (cold-junction, on board) + external cold-junction probes on J12. |
| Encoder A/B | IO34, IO35 | Input-only, pull-ups on the panel. Use PCNT. |
| Encoder push | IO39 | Input-only. **Poll with ≥1 ms debounce, no edge IRQ** (ESP32 IO36/39 erratum). |
| Free | IO36 | ADC1, input-only. Unused. |

Thermocouple channel n (0–7) = terminal J(n+2), silkscreen `TCn`.

### Channel ↔ relay (fixed)

**The n-th thermocouple from the top controls the n-th relay from the top.** One heater
per relay, one probe per heater.

| TC (silkscreen) | Terminal | Relay (from top) | GPIO |
|---|---|---|---|
| TC0 | J2 | K1 | IO33 |
| TC1 | J3 | K2 | IO32 |
| TC2 | J4 | K3 | IO13 |
| TC3 | J5 | K4 | IO12 |
| TC4 | J6 | K5 | IO21 |
| TC5 | J7 | K6 | IO19 |
| TC6 | J8 | K7 | IO18 |
| TC7 | J9 | K8 | IO5 |

- "Top" is the edge with the ESP32 module. The hat's top edge is flush with the
  T-Relay's, and J2 is the terminal at that edge (board y = 28.3, J9 at y = 117.2).
- Relay order and GPIOs come from LilyGO's pinmap image (`image/T-Relay8.jpg` in the vendor
  repo: K1 = IO33 at the top … K8 = IO05 at the bottom). LilyGO's ESPHome example
  (`../docs/ic/T-Relay-8-ESP32_ESPHome.yaml`, Relay #1 = GPIO33 …) agrees.
- **Trap:** the net names in the vendor *schematic* number them differently
  (`GPIO21_KT1`, `GPIO19_KT2`, … `GPIO33_KT8`). Ignore them; use the table above.
- Check on the bench in Phase 0: switch each relay alone and note which one clicks and
  which LED lights.
- The pairing is a constant table in `board.h`, not a setting. A channel can be disabled
  (no probe or heater fitted); its relay then stays off.

## 3. Architecture

FreeRTOS tasks, each registered with the task watchdog:

```
 measure (prio high) ──► sensor snapshot (mutex) ◄── control (1 Hz)  ──► relay outputs
   SPI: MAX31856                                │                      ▲
   I²C: PCF8574, INA226                         ├──► ui (20–30 Hz) ────┘ (setpoints only)
   1-Wire: DS18B20                              └──► net (Wi-Fi, OTA, MQTT/HTTP) – later
                                    safety supervisor (in control task, runs first, can veto)
```

- **I²C bus owner**: one mutex around the bus (measure task and UI's display flush share it).
  An SH1106 frame is 1 KB, about 25 ms at 400 kHz: flush in pages, never while the
  measure task waits on DRDY.
- **Modules** (`src/`): `board.h` (pins, addresses), `pcf8574`, `max31856`, `tc_mux`
  (channel sequencing), `ina226`, `onewire_cj` (cold junction), `relays`, `heater_ctrl`
  (PID + time-proportioning), `safety`, `ui` (screens + menu), `settings` (NVS),
  `console` (serial command shell), `net` (later).
- Hardware drivers behind small interfaces so control and safety logic can be unit-tested
  on the host (IDF `linux` target + Unity).

### Measurement cycle

1. Write PCF8574: mux address n, enable low, P4–P7 high.
2. Wait **2 ms** (input RC settling, see README "Firmware notes").
3. If DS18B20 data is fresh: write the interpolated terminal temperature for channel n into
   the MAX31856 cold-junction registers (internal CJ sensor disabled).
4. Start a one-shot conversion. Wait for DRDY (via PCF8574 P6 / IO26 interrupt), with a
   timeout of about 2× the nominal conversion time (≈185 ms at 50 Hz filter, single sample).
5. Read temperature and the fault-status register. Open circuit (`OCFAULT = 01` works with
   this front end), out of range or CJ fault → channel invalid.
6. Next channel. One sweep ≈ 1.6 s for 8 channels. Skip channels configured as unused.

In parallel: DS18B20 conversion every ~2 s (750 ms at 12 bit, non-blocking), INA226 every
cycle (averaging set in its config register).

Cold junction, per channel (setting `ch<n>.cj`: `board`, `internal` or a probe's id):

- `board` (default): U7 at one end of the terminal row, U8 at the other; CJ for channel n
  = linear interpolation along the row by terminal position. Needs both. Until they are
  told apart (settings `cj.top`, `cj.bottom`), the mean of the two is used, which only works while they
  are the only DS18B20s not assigned as probes.
- a J12 probe, by ROM ID: its temperature as it is. One probe may serve several channels.
- `internal`: the MAX31856's own sensor (for a board without U7/U8).

No fallback: if the chosen reference has no reading, the channel reports NO CJ, has no
temperature, and control trips it like any thermocouple fault. A single failed DS18B20
read is not "no reading": the last good value is kept for 10 s. The bus is rescanned every
30 s, and 5 s after a failed read, so probes can be plugged in and out while running (an
unplugged probe drops out at that rescan).

INA226 calibration: shunt 1 mΩ, Current_LSB = 1 mA → CAL = 0.00512 / (0.001 A × 0.001 Ω)
= 5120. Store a gain correction factor in NVS (the TME two-terminal shunt reads a few
percent off; calibrate once against a meter).

### Heaters

**ZD-937 ceramic soldering-iron heaters, 24 V 48 W** (given 2026-12-13; e.g. Allegro
offer 15499170800). Per heater: 2 A / 48 W hot, **4 A / 96 W cold** (2× surge), about
12 Ω hot, 6 Ω cold. Eight of them: 384 W hot, **768 W cold**.

- **Relays are fine:** 4 A cold peak against the HRS4H's 10 A.
- **Supply:** hot, all eight fit the 440 W budget with room to spare; cold they do not.
  The power manager starts them one at a time (4 fit cold at once, the rest follow as
  the first ones warm).
- **They heat fast and must never run without their probe.** A ceramic soldering heater
  has little mass; at full power in free air it overheats within a minute or two. Hence
  the runaway rule in "Safety" (heating with no temperature rise → off).
- ZD-937 / Hakko-936-style heaters often have a **built-in sensor** (extra wire pair).
  On many clones it is a PTC thermistor (~50 Ω), not a thermocouple: it cannot go to the
  MAX31856 inputs. The plan assumes separate thermocouples on J2–J9. If the built-in
  sensor is to be used, measure its pair first: a few Ω and millivolts when heated →
  thermocouple; tens of Ω → PTC (needs a different front end).

### Heater control

- Eight independent loops: TCn controls relay K(n+1), fixed (table in section 2).
- **Implemented first: on/off with hysteresis** (default 2 °C below the setpoint) and a
  minimum relay on/off time of 5 s. Manual mode: fixed duty in a 20 s window, windows
  staggered. PID comes later, once the real thermal response is logged.
- Relays are mechanical: **time-proportioning PID with a long window** (start with 60 s,
  minimum on/off time ~5 s), or plain hysteresis for slow loads. Check the HRS4H electrical
  life in its datasheet (typically ~100k operations at rated load): a 60 s window is
  one on/off cycle per minute, i.e. roughly 1,700 h of continuous operation per 100k. If
  that is too short, consider SSRs for the busiest channels.
- Each loop only produces a **request** (relay k wants to be on / off). Whether it may
  turn on is decided by the power manager below.

### Power manager (500 W supply)

The heaters share one **500 W, 24 V supply** (≈ 20.8 A), which **also powers the T-Relay**
(confirmed 2026-12-13). The INA226 measures the total heater power: everything that
flows into J11 → R6 → relay COMs. **Turning heaters on is sequenced and budgeted so the
supply is never overloaded.** Turning off is never delayed.

What the INA226 does *not* see: the T-Relay and the hat, which draw from the same supply
before the shunt. That is a fixed reserve.

**The heaters draw more power cold than hot** (resistance rises with temperature;
confirmed 2026-12-13). Consequences, all handled below:

- A heater's power is not one number. Each heater has a **cold (peak) power**, drawn
  right after it switches on from cold, falling towards a **hot (running) power** as the
  element warms. **The cold surge is 2× the hot power** (given 2026-12-13). How fast it
  decays is not known yet.
- The 18.75 A ≈ 450 W in the main README is the hot total. **Cold, all eight together
  draw about 900 W**, nearly twice the supply. The sequencing is essential, not a nicety.
- **Relay rating:** the HRS4H is rated 10 A per contact. With a 2× surge, any heater that
  draws more than **5 A (120 W) hot** goes past 10 A when cold. The README only says each
  heater is under 10 A hot. Check each heater's hot current; for those above 5 A, check
  the relay datasheet's inrush/resistive-load figures or move that heater to an SSR or a
  bigger relay.
- With the ZD-937 heaters (48 W): the relay concern above does not apply (4 A cold).
- A heater cools during the off part of its window, so every turn-on surges somewhat,
  not just the first of the day. Longer windows mean fewer, smaller surges.
- A heater already running only gets *less* hungry as it warms. So the measured total
  never rises by itself; it rises only when a relay closes. The budget only has to be
  checked at turn-on.

Settings (NVS, editable in the menu):

| Setting | Default | Meaning |
|---|---|---|
| Supply rating | 500 W | |
| Usable fraction | 90 % | Budget = rating × fraction − reserve |
| Logic reserve | 10 W | T-Relay + hat + relay coils, not seen by the INA226. Measure once on the bench (supply current with all heaters off) and set it. |
| → Budget | **440 W** | |
| Start interval | 2 s | Minimum time between two relay turn-ons |
| Assumed cold power | 240 W | For a heater not measured yet (10 A × 24 V, the relay's rating, i.e. the worst a heater may legally surge) |
| Surge factor | 2.0 | Cold peak ÷ hot power. Floor for `P_cold_k` (below) |

Learned per heater (NVS):

| Value | How it is measured |
|---|---|
| `P_cold_k` | Peak of the power step in the first second after turn-on, taken from the first INA226 readings after the relay contacts settle (skip ~20 ms of bounce). Kept as a **fast-up, slow-down** maximum: a higher peak replaces it at once; a lower one lowers it only by 5 % per turn-on. **Never below surge factor × `P_hot_k`**, so a peak the 9 ms sampling misses still counts as 2×. |
| `P_hot_k` | Heater k's share of the total after it has been on ≥ 60 s with no other relay changing. Display and plausibility only, never used to allow a start. |
| Decay curve (optional) | Power at 1 s, 10 s, 60 s after a cold start, recorded by "Relearn". Shown in the menu; used to tune the start interval. |

Rules, run in the control task (≥ 10 Hz for this part):

1. **One relay turns on at a time**, at least *start interval* apart. After a turn-on the
   next one also waits until the INA226 has delivered at least 3 fresh readings, so the
   new heater's surge is in the measured total.
2. **Budget check before every turn-on:**
   `P_measured_now + P_cold_k ≤ budget`. Always the cold value: a heater that has been off
   for half a window may be close to cold again. If it does not fit, relay k waits in the
   queue. As running heaters warm and their draw falls, budget frees up and the queue
   moves on by itself.
3. **Queue order:** largest temperature error first (relative to setpoint), ties broken
   round-robin, so no heater starves. A heater that waits longer than one window gets
   priority.
4. **Learning:** every turn-on updates `P_cold_k` (rule above); steps taken while another
   relay changed are rejected. **"Relearn heaters"** in the menu waits until all heaters
   have been off ≥ 10 min (or the user confirms they are cold), then starts each one
   alone for 60 s, recording peak, curve and hot power.
5. **Window staggering:** the eight time-proportioning windows are offset (window / 8
   apart), so turn-ons spread out instead of bunching.
6. **When demand exceeds the budget** (typical on a cold start), the queue holds heaters
   back; the PIDs see their output was not delivered and their integrators are frozen
   (anti-windup) while a heater waits.
7. **Overload reaction:** measured power > budget for > 500 ms, or > supply rating at any
   reading → turn off the most recently started heater, raise an alarm, raise that
   heater's `P_cold_k` to the overload step, and block new turn-ons for 10 s. Supply
   voltage after the shunt dropping below 22 V while a relay closes → same reaction (the
   supply is current-limiting).
8. **Relay rating:** a heater whose cold peak exceeds 10 A (240 W), measured or predicted
   as 2 × hot, gets a warning "exceeds relay rating": the HRS4H is rated 10 A per contact.
9. **No power reading, no heating:** INA226 missing or its readings stale (> 1 s) → all
   heaters off (already a safety rule), because the budget cannot be checked.
10. **Cold start / resume after STOP / boot:** all requested heaters enter the queue and
    start one by one by rules 1–3. With cold heaters this takes longer than 8 × 2 s: the
    last ones start as the first ones warm up and their draw drops. The Home screen
    shows the waiting ones with `+`.

Worked example, cold start, eight equal heaters of 56 W hot (450 W / 8), 112 W cold,
budget 440 W:

- 0 s, 2 s, 4 s: K1, K2, K3 start → about 336 W while all three are still cold.
- K4 would need 336 + 112 = 448 W > 440 W: it waits until the first three have warmed a
  little (their draw falling towards 168 W).
- From then on each further heater starts as soon as the falling total leaves room for
  112 W. Once all are hot: 450 W at 100 % duty, which is just over the budget, so in
  steady state at full demand one heater at a time sits out part of its window.
- How long the cold start takes depends on the surge decay time (unknown yet: seconds
  for a thin wire element, minutes for a heavy cartridge).

Later refinement, once the decay curve is measured: on a restart within a window, use
`P_hot_k × (1 + f(time off))` instead of the full cold peak, with `f` rising from 0 to 1
as the heater cools. That frees the extra headroom the always-cold rule holds back in
steady state (one heater's hot power at most). Not needed for safety.

INA226 setup for this: continuous shunt + bus conversion, 1.1 ms each, averaging 4 →
a fresh reading about every 9 ms. Around a turn-on the measure task reads it at that rate
for 1 s to catch the peak; otherwise every 50 ms (it shares the I²C bus with the PCF8574
and the display). The budget check uses the maximum of the last 100 ms, not the mean.

### Safety (non-negotiable, implemented before any control loop)

- All relays off at boot, on reset, on panic, and whenever the safety supervisor trips.
- Per channel: thermocouple fault, stale reading (> 5 s old), or over-temperature limit
  → that heater off and latched until acknowledged on the panel.
- Global: watchdog timeout of any task → reboot with relays off. INA226 unreachable,
  stale or bus voltage out of range → all off.
- Power overload → rules 7–8 of the power manager.
- **Power plausibility using the INA226**: when relay k switches on, the step in total
  power must lie between that heater's `P_hot_k` × 0.75 and `P_cold_k` × 1.25; when it
  switches off, the drop must be near its present share. No step on turn-on →
  heater open / relay failed. Current with all relays off → welded relay contact:
  alarm (the firmware can no longer switch that heater off; say so on screen).
- **Runaway:** a heater on for 60 s whose probe has risen less than 5 °C (while still well
  below setpoint) → off + alarm. Catches a probe that fell off the heater.
- Max-on-time limit per heater as a last-resort backstop (runaway rule covers most of it).
- Hardware over-temperature cut-out (thermal fuse/thermostat on the heater) is still
  recommended: firmware cannot protect against a welded relay.

### UI (front panel: SH1106 128×64, encoder, CONFIRM, BACK, encoder push)

Full design in **[UI.md](UI.md)**: input events, screens (Home with all 8 channels,
Channel detail, alarm popup, STOP), menu tree, burn-in care, software structure and a
host simulator. Key rule: **BACK held 2 s = all heaters off, from any screen.**

## 4. Phases

| Phase | Content | Done when |
|---|---|---|
| 0. Bring-up (optional MicroPython or C++ console) | I²C scan finds 0x38/0x40/0x3C; PCF8574 drives mux lines, reads buttons; MAX31856 registers read back; one TC reads room temperature; DS18B20 ROM IDs found; INA226 reads 24 V; relays click one by one; check relay behaviour across reset | Every chip on the hat answers |
| 1. Project skeleton | IDF project (`CMakeLists.txt`, `sdkconfig.defaults`, partition table with two OTA slots, `idf_component.yml`, pinned IDF version), `board.h`, serial console, task + watchdog layout, relays-off-at-boot, CI build | Builds, boots, console works |
| 2. Drivers | PCF8574, MAX31856 (one-shot, faults, CJ override), INA226, DS18B20, encoder (PCNT), buttons | Console commands read every sensor |
| 3. Measurement task | Full sweep, CJ interpolation, sensor snapshot, timing measured | 8 channels at ~1.6 s, faults reported per channel |
| 4. Safety supervisor + power manager | All safety rules and the power manager, with host unit tests (simulated heaters and INA226) | Fault injection (unplug TC, kill a task, unplug INA226) turns relays off |
| 5. UI | Per [UI.md](UI.md): driver, input layer, simulator, Home/Channel/STOP/alarm, menu, settings in NVS. STOP and alarm screens land before Phase 6 | Usable without a PC |
| 6. Control | Time-proportioning PID per relay, window staggering, power learning, queue | Holds setpoint on real heaters; cold start of all 8 never exceeds the budget (log the INA226 during it) |
| 7. Network (optional) | Wi-Fi provisioning, OTA (two slots), MQTT with Home Assistant discovery and/or small web page | Remote monitor + setpoint change; OTA tested |
| 8. Calibration & soak | Shunt gain, TC offsets, CJ check at full current (README: R6/J11 heat mid-row), 48 h soak | Numbers written into README |

## 5. Open questions (answers change the plan)

1. **What is it controlling?** (process, temperature range, how fast the loads respond)
   → PID vs hysteresis, window length, limits. Heater: ZD-937 48 W (answered).
2. **Remote access needed?** Home Assistant (via MQTT discovery) / MQTT / web page / none.
3. Thermocouple type (K assumed).
4. The surge is 2×; **how fast does it decay?** Measure one heater from cold with a
   clamp meter or the INA226 ("Relearn") in Phase 6; it sets how long a cold start takes.
5. ~~Hot current of each heater~~: 2 A (48 W), 4 A cold. Within the relay rating.
   Relay *life* is the remaining concern: fast heaters switch often (see "Heater control").
6. Programming: T-U2T over the T-Relay's USB-C (README). Confirm auto-reset works with
   the hat fitted (H2 covers the reset button).

## 6. Implementation status

Code layout:

| Path | What |
|---|---|
| `components/board/include/board.h` | Pins, I²C addresses, PCF8574 bits, channel ↔ relay table, CJ geometry |
| `components/core/` | **Hardware-free logic**, host-tested: power manager, MAX31856 encode/decode, CJ interpolation, the settings table |
| `components/drivers/` | I²C bus, relays, PCF8574A, MAX31856, INA226, SH1106, encoder (PCNT) |
| `components/gfx/` | Framebuffer, fonts (generated by `tools/gen_fonts.py` from X11 misc-fixed, public domain), screens, the settings menu |
| `main/` | Tasks: `power_task` (INA226 → power manager → relays, control, safety), `measure_task` (thermocouple sweep, 1-Wire), `ui_task` (panel), `console`, `web`, `state` (settings in NVS, alarms), `settings_access` (the settings table against the live firmware) |
| `bootloader_components/relays_off_hook/` | Drives the relay pins low in the 2nd-stage bootloader |
| `test/host/` | Host tests (`test_core`, `test_settings`, `test_menu`) and the screen renderer (`render_screens`) |

Done:

- Relays low from the bootloader on; all channels start in mode OFF after every boot.
- Power manager as designed (budget 440 W, one start at a time, 2 s apart, cold-peak
  learning, 2× surge floor, overload / supply-sag shedding, no reading → all off). Host
  test with simulated ZD-937 heaters: a cold start of all eight peaks at the budget and
  never above it.
- Thermocouple sweep through the muxes (2 ms settle, one-shot, /DRDY via the PCF8574,
  fault register). An empty input reports OPEN without upsetting the other channels.
  Cold-junction reference per channel (U7/U8 interpolated, a J12 probe, or internal), NO CJ
  error instead of a fallback.
- Safety: TC fault, stale reading (5 s), over max temperature, runaway, STOP, task
  watchdog (3 s), INA226 missing → no heating.
- **Main screen (all heaters)**: turn = setpoint for all heaters, push = start/stop,
  OFF/HEATING/READY/HOT state. See UI.md 3a.
- **Wi-Fi + web page**: its own access point (`hat-XXXX`, WPA2, password generated on first
  boot) or, with `set wifi.mode client`, a client of the home network (`wifi.home`,
  `wifi.home_pass`). Either way the page is at `http://<wifi.hostname>.local/` (mDNS,
  default `hat`); the IP and connection state are under Network in the panel menu and in
  the console `wifi` command. Changes apply after a reboot; no automatic fallback to the
  access point (switch Mode back on the panel). Clear a text setting with `set <key> ""`.
  The page (`main/web/index.html`) has no outside resources, so it works without internet
  in AP mode; its typeface is Ubuntu Sans (Ubuntu Font Licence), subset to Latin, in
  `main/web/font.woff2` (36 KB), served from flash with a week's cache.
- **Settings everywhere**: every setting is described once in `core/setting_table`
  (key, label, unit, range, rules) and edited from the panel menu (hold push on the
  main screen, UI.md 5), the web page's Settings tab and the console (`settings`, `get`,
  `set`). Ranges are raw; what a heating channel measures (fitted, type, cold junction,
  U7/U8) cannot change while it heats.
- **Service mode** (hold encoder push on Home): switch each heater by hand, every
  thermocouple's temperature and the total current on one screen. See UI.md 4a.
- Panel: Home, Channel (setpoint, mode, manual duty), confirm dialog before heating,
  alarm popups, STOP (BACK held 2 s), dimming after 60 s, sleep after 10 min.
- Serial console: `status`, `settings [prefix]`, `get <key>`, `set <key> <value>`,
  `ch <n> auto|man|stop`, `all set|auto|stop`, `ow`, `relay <k> pulse`, `power`
  (`power reset`, `power calibrate <meter A>`), `wifi`, `stop`, `resume`, `alarms`, `ack [id]`, `i2cscan`.

Not done yet (next steps):

- PID control; "Relearn heaters"; window staggering in Auto mode.
- Pixel shift on the OLED, QR code, Wi-Fi/OTA/MQTT (Phase 7).
- Bring-up on the real board is under way (README "This unit"). Tested: every chip
  answers, thermocouple sweep and faults (channels 0 and 2), cold junction from U7/U8 /
  internal, front panel (display, encoder, buttons), relays switched from the panel,
  console, flashing. Not tested yet: channels 1 and 3–7 with a probe, INA226 under load,
  heaters, shunt calibration.

## 7. Building and flashing

Toolchain: ESP-IDF **v6.1.1**, pinned. Easiest through Docker (no local install):

```sh
cd firmware
docker run --rm -u $(id -u):$(id -g) -e HOME=/tmp -v "$PWD":/project -w /project \
    espressif/idf:v6.1.1 idf.py build
```

Flash through the T-U2T on the T-Relay's USB-C (pass the serial device into the
container, or flash from the host with esptool). That USB-C socket is not USB: D+/D− carry
the ESP32's UART, CC carries GPIO0 and SBU carries EN, for LilyGO's T-U2T adapter (USB-serial
and auto-reset). Any USB-UART works instead on the UART header with RTS → EN and DTR → IO0
(the usual two-transistor circuit; wired directly it works too, but opening the port then
resets the board). Flash only the app (`app-flash`, or esptool `write-flash 0x20000
build/hat_fw.bin`) to keep the settings in NVS.

```sh
docker run --rm -it --device=/dev/ttyACM0 -v "$PWD":/project -w /project \
    espressif/idf:v6.1.1 idf.py -p /dev/ttyACM0 flash monitor
```

The first build downloads `espressif/onewire_bus` and `espressif/ds18b20` into
`managed_components/` (ignored by git; versions pinned in `dependencies.lock`).

Host tests and screen previews (plain CMake + g++, no ESP-IDF):

```sh
cmake -S test/host -B build-host && cmake --build build-host
./build-host/test_core
./build-host/render_screens /tmp/screens && python3 tools/pbm_to_png.py /tmp/screens
```

### Bring-up on the real board (Phase 0)

Heaters **disconnected** (or the 24 V heater feed off) for steps 1–5.

1. Boot log: every chip reports `ok` (PCF8574A, INA226, SH1106, MAX31856, encoder).
   `i2cscan` shows 0x38, 0x3c, 0x40.
2. `ow`: the two on-board DS18B20 appear. They are on the **bottom** of the hat, U7 next to
   J2 and U8 next to J9: warm one from below (finger, or a warm object) and watch `ow`,
   then `set cj.top <id>` for U7 and `set cj.bottom <id>` for U8 (the id is the 6-digit
   column of `ow`; or the panel menu, Sensors). Until then `board` uses their mean.
3. `set ch0.fitted on`, a thermocouple on J2: `status` shows room temperature on channel 0; heat the
   tip and watch it **rise**. If it falls, the probe is reversed (type K: red is −, the
   magnetic lead is −); a reversed probe reads `2 × CJ − tip`, plausible at room temperature.
   Repeat per channel; unplug one to see `OPEN`. Only mark channels with a probe as fitted.
4. Panel: turn the encoder (highlight moves on Home), push opens the channel, BACK
   returns, BACK held 2 s shows STOP, CON twice resumes. Hold push on the main screen: the
   settings menu.
5. `relay 1 pulse` … `relay 8 pulse`: check that **K1 is the top relay** and the order
   runs downwards (README section 2). With no heater power, the INA226 sees no reading
   change; that is fine.
6. With 24 V on J11 and one heater + its probe on channel 0: `set ch0.setpoint 150`, then on the
   panel set mode AUTO and confirm. Watch `power` (learned cold/hot watts) and `status`.
7. Calibrate the shunt gain against a meter: with current flowing, `power calibrate <meter A>`
   (or the menu, Sensors → Calibrate I).

