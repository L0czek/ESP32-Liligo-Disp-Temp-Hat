# Schematic review – ESP32 LilyGO T-Relay 8CH temperature / heater hat

## Plan
1. Gather design data: netlist, component list, schematic render (KiCad MCP).
2. Download datasheets to `docs/ic/`: TMUX1108, MAX31856, PCF8574A, SN74LVC1G04, INA215 (INA21x), DS18B20 (1-Wire probe), LilyGO T-Relay 8CH schematic/pinout.
3. Host interface – J1 vs. T-Relay header: power rails, voltages, GPIO capabilities (ADC1/ADC2, strapping pins, input-only pins).
4. U2 MAX31856: supply, pinout, input network (filter, BIAS), fault/DRDY outputs, SPI.
5. U1/U3 TMUX1108: supply, pinout (VSS pin), signal range, Ron/leakage impact on TC measurement, EN logic.
6. U4 PCF8574ATS: supply, pinout, address, I/O usage (quasi-bidirectional with push-pull/open-drain sources), INT, I2C pull-ups.
7. U5 74LVC1G04: supply, pinout, power-up state of TC_EN.
8. U6 INA215 + R6 shunt: supply, common-mode range, gain/range vs. ESP32 ADC, shunt rating, heater return path.
9. Passive/power: L1/C filter on VAA, decoupling, values, footprints.
10. Misc: 1-Wire, connectors, ERC.
11. Summary of issues, ranked.

## Findings

Datasheets in `docs/ic/`: tmux1108.pdf, PCF8574_PCF8574A.pdf (NXP), pcf8574a_ti.pdf, sn74lvc1g04.pdf,
ina210-ina215.pdf, DS18B20.pdf, T_Relay8_ESP32_schematic.pdf (+ ESPHome yaml / pinout md).
**MAX31856.pdf is missing**: analog.com, Mouser and LCSC all refused automated download. The U2 checks below
use well-known MAX31856 values and are marked *(unverified)* until the PDF is added.

Severity: **CRIT** = board will not work / damage, **MAJOR** = function broken or badly degraded,
**MINOR** = should fix, **INFO** = note / verify.

### Step 1/3 – Host interface (J1 ↔ T-Relay-8 header P5)
T-Relay-8 P5 (from LilyGO schematic): 1 GND, 2 3V3, 3 GND, 4 3V3, 5 IO14, 6 IO2, 7 IO15, 8 IO4, 9 IO35,
10–14 NC, 15 IO39, 16 IO36, 17 IO34, 18 GND, 19 IO26, 20 IO27, 21 IO22, 22 IO23.
Relays use IO33/32/13/12/21/19/18/5 and LED IO25, so there is **no conflict** with hat signals.

The hat J1 netlist matches P5 only with an **odd↔even column swap** (hat pin 1 = P5 pin 2, etc.). With that
swap, every power and NC pin lines up, so the swap looks intentional. Resulting map:

| Hat J1 | Net | P5 | ESP32 |
|---|---|---|---|
| 1,3 | VCC | 2,4 | 3V3 (so VCC = 3.3 V) |
| 2,4,17 | GND | 1,3,18 | GND |
| 5 | TC_MISO | 6 | IO2 (strapping) |
| 6 | TC_SCK | 5 | IO14 |
| 7 | TC_CS | 8 | IO4 |
| 8 | TC_MOSI | 7 | IO15 (strapping) |
| 10 | ONEWIRE | 9 | **IO35 (input-only)** |
| 15 | EXPANDER_INT | 16 | IO36 (input-only) |
| 16 | ENCODER_B | 15 | IO39 (input-only) |
| 18 | ENCODER_A | 17 | IO34 (input-only) |
| 19 | I2C_SDA | 20 | IO27 |
| 20 | CURRENT_SHUNT | 19 | **IO26 = ADC2_CH9** |
| 21 | I2C_SCL | 22 | IO23 |
| 22 | JOYSTICK_PUSH | 21 | IO22 |

- **I-01 INFO/verify – J1 mirroring vs. footprint side.** J1 (PinSocket_2x11, THT) is on **F.Cu** in the PCB.
  The odd/even swap only holds if the socket is physically fitted from the **bottom** of the hat, so the
  footprint is seen mirrored. If it is assembled on the top, as the footprint/3D/assembly files say, every
  signal is shifted by one column, **3V3 shorts to GND**, and the T-Relay's RT9080 LDO is overloaded.
  Confirm the intent, and either move J1 to B.Cu (KiCad then mirrors it correctly) or add a clear
  silkscreen/fab note. Also check the header X/Y position and mounting holes against `dxf/T-Relay8-ESP32.dxf`.
- **I-02 CRIT – 1-Wire on GPIO35.** GPIO34–39 are input-only on ESP32 and cannot pull the bus low, so
  1-Wire (DS18B20) **cannot work**. There is also no 4.7 kΩ pull-up on ONEWIRE (DS18B20 datasheet requires
  ~4.7–5 kΩ), and GPIO35 has no internal pull-up. Fix: move ONEWIRE to a bidirectional GPIO and add
  4.7 kΩ to VCC. The only free bidirectional pins on P5 are already used, so one option is to swap with
  JOYSTICK_PUSH (IO22) and move the push-button to an input-only pin with an external pull-up.
- **I-03 MAJOR – CURRENT_SHUNT on GPIO26 (ADC2).** ADC2 cannot be used while Wi-Fi is active on ESP32, and
  this product is a Wi-Fi relay controller. The only ADC1 pins on P5 are IO34/35/36/39, which are now used for
  encoder/INT/1-Wire. Rework the map: e.g. CURRENT_SHUNT → IO34/35/36/39 (ADC1), and encoder/INT → IO26/IO27-class pins.
- **I-04 MAJOR – Encoder on GPIO34/39 without pull-ups.** Input-only pins have no internal pull-ups. Unless the
  panel on J10 provides them, ENCODER_A/B float. Add 10 kΩ pull-ups (+ optional RC debounce) on the hat.
- **I-05 MINOR – GPIO36/39 spurious-edge erratum.** ESP32 errata: GPIO36/39 see short low pulses when the
  SAR ADC / Wi-Fi power-save toggles, which causes false interrupts. EXPANDER_INT (IO36) and ENCODER_B (IO39)
  are interrupt sources. Avoid IO36/39 for interrupts, or debounce in firmware.
- **I-06 MINOR – TC_CS (IO4) has no pull-up; MISO is on strapping pin IO2.** During reset/boot, IO4 floats or is
  pulled down, so the MAX31856 can be selected, and SDO can then drive IO2. IO2 must be low/floating for serial
  download mode. Add a 10 kΩ pull-up on TC_CS to VCC (keeps U2 deselected at boot).
- **I-07 INFO** – IO15 (MOSI, strapping: boot-log enable) only drives the MAX31856 SDI input: OK. IO14 outputs
  PWM at boot: harmless to the MAX31856 while CS is high (needs I-06).

### Step 4 – U2 MAX31856 *(unverified – datasheet missing)*
- Supply: AVDD = VAA (VCC filtered via L1), DVDD = VCC 3.3 V → within 3.0–3.6 V. OK.
- Pinout (1 AGND, 2 BIAS, 3 T−, 4 T+, 5 AVDD, 6 DNC, 7 DRDY, 8 DVDD, 9 CS, 10 SCK, 11 SDO, 12 SDI,
  13 FAULT, 14 DGND) matches the KiCad symbol. DNC is left open: OK.
- Decoupling: C4 (DVDD), C5 (AVDD): OK.
- Input filter: 100 Ω series + 100 nF differential + 2×10 nF common-mode, giving τ ≈ 20 µs. That is fine for
  OCFAULT = 01 (low-resistance, τ < 2 ms). BIAS goes to T− through the mux and R2: functionally OK.
- **I-08 MAJOR – Cold-junction error.** The MAX31856 measures the cold junction on its own die, but the TC-to-copper
  junctions are the 8 Phoenix terminals J2–J9, spread over ~90 mm along the board edge. The shunt R6/J11
  (heater current) sits right next to J6–J9. Any gradient between a terminal and U2 is an uncorrected error
  (≈ 1 °C per °C of gradient). Put the terminals in an isothermal row close to U2, keep heat sources (R6,
  L1) away, consider copper pours/thermal slots, and calibrate with the CJ offset register.
- **I-09 MINOR – Mux settling / firmware.** After switching channels the 100 nF differential cap still holds the
  previous TC voltage, and a conversion already in progress mixes both channels. Firmware must: switch the mux →
  wait ≥ 5τ → start a 1-shot conversion (or discard the first auto-conversion), then read.
  An 8-channel scan takes ≈ 8 × (conversion time, ~150–200 ms with the 50/60 Hz filter) ≈ 1.5 s.
- **I-10 INFO** – DRDY and FAULT go to the PCF8574 (P6/P7). The PCF8574 quasi-bidirectional pull-up
  (30–300 µA) works as the pull-up whether these pins are open-drain or push-pull. Firmware must keep P6/P7 written
  as '1', otherwise the PCF8574 sinks up to 25 mA against the output. DRDY polled over 100 kHz I²C is slow but works.
- **I-11 MAJOR (safety) – Thermocouple type / grounded probes.** The inputs are biased near AGND, with an
  allowed range of roughly GND…AVDD. A grounded-junction or exposed probe touching a heater at another
  potential (mains heater, or a DC heater whose return is lifted by R6) puts that voltage on T±, and therefore on the
  TMUX1108 (see I-13). Use insulated/ungrounded-junction probes only, and document this.

### Step 5 – U1/U3 TMUX1108PW
- Supply 1.08–5.5 V single: VDD = 3.3 V. OK. VSS (pin 3) to GND: allowed for single supply (datasheet Table 5-1).
- Pinout (A0 1, EN 2, VSS 3, S1–S4 4–7, D 8, S8–S5 9–12, VDD 13, GND 14, A2 15, A1 16) matches the symbol.
- Logic: VIH ≥ 1.49 V. The PCF8574 weak high (≥30 µA into ~nA CMOS load) and the 74LVC1G04 output both meet it. OK.
- Ron ≤ 4.5 Ω, leakage ≤ 1 nA → negligible error (<1 µV) with 100 Ω filter. OK. Charge injection 1 pC is negligible on 100 nF.
- U1 and U3 share A0–A2/EN, so the + and − legs switch together. OK. Decoupling C6/C7: OK.
- **I-12 INFO** – Channel numbering: TCn → Sn+1 (TC0 = S1 → address 0). Note for firmware.
- **I-13 MAJOR – No input protection on 16 external lines.** Sx abs max is −0.5 V…VDD+0.5 V with 10 mA max
  clamp current. The thermocouple wires run straight from terminal to mux pins with no series R and no TVS/clamp,
  so ESD, induced spikes from heater wiring, or a probe touching a live heater (I-11) will destroy U1/U3.
  Add per-line series resistors (e.g. 1 kΩ is usually acceptable with MAX31856 open-circuit
  detection, but check OCFAULT limits) plus low-leakage ESD diodes / TVS arrays at the terminals.

### Step 6 – U4 PCF8574ATS
- VDD 2.5–6 V → 3.3 V. OK. SSOP20 pinout (INT 1, SCL 2, SDA 4, VDD 5, A0 6, A1 7, A2 9, P0 10, P1 11, P2 12,
  P3 14, VSS 15, P4 16, P5 17, P6 19, P7 20, NC 3/8/13/18) matches the symbol. OK.
- Address pins are held by solder jumpers (default GND) → **0x38**. The datasheet requires A0–A2 not floating; the
  "Bridged12" default ensures that. OK. INT is open-drain with R3 10 k: OK. C8 decoupling: OK.
- Power-on: POR sets all ports high → P3 = 1 → U5 output low → TC_EN low → mux off at boot. Good design.
- **I-14 MINOR – I²C speed limit 100 kHz.** The PCF8574(A) is rated to fSCL = 100 kHz only. The display panel on
  J10 is on the same bus, so the whole bus must run at 100 kHz (400 kHz will violate the PCF8574 timing).
  Alternatives: PCA8574 / PCF8574 successors (400 kHz, same pinout/address scheme – check package) or TCA9534.
- **I-15 MINOR – I²C pull-ups 10 kΩ.** At 100 kHz the max bus capacitance with 10 kΩ is ≈ 118 pF (tr ≤ 1 µs). The
  bus leaves the board to the panel on J10 (cable + panel). Use 4.7 kΩ (or 2.2 kΩ), and account for any
  pull-ups already on the panel.
- **I-16 INFO – Address conflict.** The PCF8574A range is 0x38–0x3F. If the J10 panel has an SSD1306/SH1106 OLED (0x3C/0x3D),
  do not set the jumpers to A2..A0 = 100/101.
- **I-17 INFO** – Joystick CONFIRM/BACK on P4/P5 rely on the PCF8574 weak pull-up (≥30 µA). That works with buttons
  to GND, but there is no ESD protection on these external lines.

### Step 7 – U5 74LVC1G04 (SOT-23-5)
- VCC 1.65–5.5 V → 3.3 V. OK. Pinout (1 NC, 2 A, 3 GND, 4 Y, 5 VCC) matches the DBV table. C9 decoupling: OK.
- The input is driven by the PCF8574 quasi-bidirectional port: the LVC CMOS input needs no current. OK.
- **I-18 INFO** – During the VCC ramp before PCF8574 POR (<~1.3 V), P3 is undefined, so TC_EN can briefly glitch high.
  This is harmless (it only connects a TC channel). Optional: 100 kΩ pull-down on TC_EN to cover U5 power-up.

### Step 8 – U6 INA215 + R6 (0.5 mΩ) + J11
- Symbol: Amplifier_Current:INA199xxDCK with value INA215. The DCK pinout of INA21x (1 REF, 2 GND, 3 V+, 4 IN+,
  5 IN−, 6 OUT) is the same as INA199, so the pinout is OK. Set the lib/value/MPN explicitly (INA215**A/B/C**IDCKR).
- Supply 2.7–26 V → VAA 3.3 V. OK. REF = GND → unidirectional. C14 decoupling: OK.
- **I-19 CRIT/ASK – What heater/current is measured?** The T-Relay relays are rated 250 VAC/10 A. If the heater is mains AC,
  this circuit must **never** carry it: INA215 VCM is −0.3…26 V and it is DC-only/unidirectional (REF=GND), and the
  sense node is bonded to logic GND/ESP32. AC mains needs an isolated sensor (CT, ACS7xx, or isolated amp).
  This circuit is only valid for a **DC heater ≤ 26 V**.
- **I-20 MAJOR – Shunt not Kelvin-connected; heater current flows in logic GND.** R6 pin 2 and U6 IN− (pin 5) are
  both just the global **GND** net, and J11 pin 2 is also GND. So (a) the heater return current flows through the
  hat's ground plane from R6 to J11.2 (and possibly back through the T-Relay), and (b) IN− senses at an arbitrary
  GND point. With a 0.5 mΩ shunt, a few hundred µΩ of plane/pad resistance means a 10–100 % error, plus
  amp-level ground bounce under the MAX31856 (µV signals!) and the ESP32.
  Fix: separate net `HEATER_RTN` from J11.2 to R6.2, add a **net-tie** at R6.2 to GND (single point), and route
  IN+/IN− as a Kelvin pair from the R6 pads (4-terminal shunt footprint recommended).
- **I-21 MAJOR – Scaling.** 0.5 mΩ × 75 V/V = 37.5 mV/A. The output swings to VAA−0.2 V ≈ 3.1 V → ~82 A full scale,
  while J11 (Phoenix MCV 1,5, rated ~8 A) and the relays (10 A) limit the real current to ≤ 10 A → ≤ 0.375 V out.
  The ESP32 ADC is very non-linear below ~0.1–0.15 V and has poor offset, so resolution is ~0.1–0.3 A at best.
  For 10 A FS: 5 mΩ × 50 V/V (INA213) = 2.5 V, or 2 mΩ × 100 V/V (INA214) = 2.0 V.
  Also add an RC (e.g. 1 kΩ + 100 nF) on OUT before the ADC pin.
- **I-22 MINOR – Connector rating.** Check the J11 current rating against the heater current. The MCV 1,5/2-G-5.08 is ~8 A max.

### Step 9 – Power / passives
- **I-23 MINOR – L1 value "100uF".** This is an inductor, so the value is wrong (100 µH?). An LC of 100 µH with 40 µF of ceramics resonates at
  ~2.5 kHz with Q ≫ 1 (very low ESR). Wi-Fi TX bursts on the 3V3 rail can excite it, making VAA ring worse than
  the input. Use a ferrite bead (e.g. 600 Ω@100 MHz, low DCR) or add damping (1 Ω series / electrolytic). Check that
  the 1210 part's DCR × (MAX31856 + INA215 ≈ 2 mA) is negligible. OK either way.
- **I-24 MINOR – "20uF" is not a standard value.** Use 22 µF (X5R/X7R, ≥10 V, 1206). Note the DC-bias derating.
- **I-25 INFO** – ERC: 3 errors "Input Power pin not driven" on VCC, VAA, GND. Add PWR_FLAGs (cosmetic). The
  remaining 148 warnings concern library-table configuration only.
- **I-26 INFO** – Hat load on the T-Relay 3V3 (RT9080, 600 mA, shared with ESP32 Wi-Fi) is small (<10 mA + panel). OK.

---
## Revision 2 – after design answers (2026-11-11)
Inputs: heater = **24 V DC, ~450 W → ~18.75 A total**; J1 socket is soldered on the **bottom** (odd/even swap
intended, I-01 closed – add a fab/silk note "J1 mounted on bottom side"); panel = 1.3" SH1106 OLED + encoder +
buttons (I²C 0x3C assumed; listing not readable, pull-ups unknown); 1-Wire is wanted for an external
cold-junction sensor whose value is written into the MAX31856.

### New J1 pin map (fits everything, ADC1 for current, 1-Wire on a bidirectional pin)
| Hat J1 | P5 | ESP32 | Signal (new) | Was | Notes |
|---|---|---|---|---|---|
| 5 | 6 | IO2 | TC_MISO | same | + **10 k pull-up on TC_CS** keeps SDO hi-Z at boot (IO2 strap) |
| 6 | 5 | IO14 | TC_SCK | same | |
| 7 | 8 | IO4 | TC_CS | same | add 10 k to VCC |
| 8 | 7 | IO15 | TC_MOSI | same | |
| 19 | 20 | IO27 | I2C_SDA | same | pull-up 4.7 k |
| 21 | 22 | IO23 | I2C_SCL | same | pull-up 4.7 k |
| **22** | 21 | IO22 | **ONEWIRE** | JOYSTICK_PUSH | + 4.7 k to VCC |
| **20** | 19 | IO26 | **EXPANDER_INT** | CURRENT_SHUNT | R3 10 k stays |
| 18 | 17 | IO34 | ENCODER_A | same | + 10 k pull-up (DNP if panel has them) |
| **10** | 9 | IO35 | **ENCODER_B** | ONEWIRE | + 10 k pull-up (DNP if panel has them) |
| **15** | 16 | IO36 | **CURRENT_SHUNT** (ADC1_CH0) | EXPANDER_INT | spare if INA226 option is used |
| **16** | 15 | IO39 | **JOYSTICK_PUSH** | ENCODER_B | + 10 k pull-up; poll + debounce (IO39 erratum) |
Resolves I-02, I-03, I-04 (with pull-ups), I-05 (no edge interrupts on IO36/39), I-06.
J10 is unchanged (net names follow).

### Current measurement at 18.75 A (I-19…I-22 updated)
- I-19 closed (24 V DC is OK for the INA21x CM range only in low-side; high-side at 24 V is too close to the 26 V abs max).
- **J11 (MCV 1,5, ~8 A) is far too small** → a ≥30 A-class PCB terminal (≥7.5 mm pitch) or M4 lugs, with wide pours
  (≥10–12 mm at 1 oz, preferably 2 oz copper, both layers). Keep this away from J2–J9/U2 (cold junction!).
- **Ground loop (new, I-27 MAJOR):** with low-side sensing the hat GND is bonded to PSU− at R6. The T-Relay is also
  bonded to PSU− via its DC_IN, so part of the 18 A returns through the J1 GND pins and the T-Relay ground.
- **Recommended:** replace U6/R6 with **INA226 (or INA228) high-side on I²C**: CM 0–36 V, address 0x40, no ADC pin, and it also
  measures bus voltage/power. Shunt **2 mΩ 4-terminal 2512 (3 W)** → 37.5 mV at 18.75 A, FS ≈ 41 A, 0.7 W.
  PSU+ → J11.1 → shunt → J11.2 → relay COMs; no heater current in hat GND at all. Frees IO36.
- **If INA215 is kept:** R6 = 1 mΩ 4-terminal (75 mV/A → 1.41 V at 18.75 A, ≈32 A at the 2.45 V ADC limit), separate
  HEATER_RTN net with **net-tie** at R6, Kelvin IN+/IN−, RC 1 k/100 nF on OUT. The ground loop (I-27) remains.

### Cold-junction sensor via 1-Wire
- DS18B20 is ±0.5 °C (−10…+85 °C) vs MAX31856 internal CJ ±0.7 °C (*unverified*). The gain comes from measuring
  **at the terminals**, not from sensor accuracy.
- Put the sensor(s) on the hat next to the terminal row: e.g. 2× **DS18B20Z (SO-8)** at both ends of J2–J9 on the same
  1-Wire bus and interpolate per channel. Keep J12 for an extra external probe. Use external VDD (not parasite power).
- Firmware: MAX31856 CR0 bit CJ = 1 (internal CJ sensor disabled), then write the CJ temperature to CJTH/CJTL
  (regs 0x0A/0x0B, write address 0x8A/0x8B) before each conversion *(register details unverified – check datasheet)*.
- Alternative needing no extra GPIO: TMP117 (±0.1 °C) on the existing I²C bus (0x48–0x4B).

### I²C bus
Devices: PCF8574A 0x38, SH1106 0x3C, (INA226 0x40), (TMP117 0x48). Do not set PCF8574A jumpers to 0x3C/0x3D.
The PCF8574 caps the bus at 100 kHz → SH1106 full frame ≈ 100 ms (~8–10 fps), OK for a menu UI.
