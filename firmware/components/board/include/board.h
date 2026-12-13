// Pins, addresses and fixed tables of the T-Relay-8 + Disp-Temp hat.
// Source of truth: ../../README.md (hat) and firmware/README.md section 2.
#pragma once

#include <cstdint>

namespace board {

constexpr int kChannels = 8;

// Relays K1..K8, counted from the top (the ESP32 module end). Active high.
// Order from LilyGO's pinmap image; NOT the KTn net names in the vendor schematic.
// Thermocouple channel n (terminal J(n+2), silkscreen TCn) controls relay K(n+1),
// i.e. kRelayGpio[n].
constexpr int kRelayGpio[kChannels] = {33, 32, 13, 12, 21, 19, 18, 5};

constexpr int kLedGpio = 25;  // red LED on the T-Relay

// SPI to the MAX31856 (SPI2 / HSPI routed through the GPIO matrix).
constexpr int kSpiSck = 14;
constexpr int kSpiMiso = 2;   // boot strap
constexpr int kSpiMosi = 15;  // boot strap
constexpr int kTcCs = 4;      // pulled up by R13

// I2C (front panel and on-hat chips).
constexpr int kI2cSda = 27;
constexpr int kI2cScl = 23;
constexpr uint32_t kI2cHz = 400000;
constexpr uint8_t kAddrPcf8574a = 0x38;  // PCF8574A, JP1..JP3 default (BOM part)
constexpr uint8_t kAddrPcf8574 = 0x20;   // plain PCF8574 with the same jumpers (found fitted)
constexpr uint8_t kAddrIna226 = 0x40;    // A0 = A1 = GND
constexpr uint8_t kAddrSh1106 = 0x3C;    // panel display

constexpr int kExpanderIntGpio = 26;  // PCF8574A /INT, R3 pull-up
constexpr int kOneWireGpio = 22;      // U7, U8 on board + J12

// Front panel (input-only pins, pull-ups on the panel).
constexpr int kEncoderA = 34;
constexpr int kEncoderB = 35;
constexpr int kEncoderPush = 39;  // poll only: IO36/39 erratum, no edge IRQ

// PCF8574A port bits.
namespace pcf {
constexpr uint8_t kMuxAddrMask = 0x07;  // P0..P2: channel 0..7
constexpr uint8_t kMuxDisable = 1 << 3;  // P3 high = muxes OFF (inverted by U5)
constexpr uint8_t kConfirm = 1 << 4;     // P4, active low
constexpr uint8_t kBack = 1 << 5;        // P5, active low
constexpr uint8_t kDrdy = 1 << 6;        // P6, MAX31856 /DRDY, active low
constexpr uint8_t kFault = 1 << 7;       // P7, MAX31856 /FAULT, active low
constexpr uint8_t kInputs = 0xF0;        // must always be written high
}  // namespace pcf

// Heater current shunt R6.
constexpr float kShuntOhm = 0.001f;

// Geometry for cold-junction interpolation (sheet coordinates, mm, y axis).
// Terminal J(n+2) is at kTerminalY0 + n * kTerminalPitch; U7 (top) and U8 (bottom)
// are the on-board DS18B20Z sensors on the back.
constexpr float kTerminalY0 = 28.265f;
constexpr float kTerminalPitch = 12.7f;
constexpr float kCjTopY = 32.06f;
constexpr float kCjBottomY = 108.30f;

// Thermocouple input settling after a mux switch (README "Firmware notes": 1-2 ms).
constexpr int kMuxSettleMs = 2;

}  // namespace board
