// Thermocouple helpers: MAX31856 register encoding and cold-junction interpolation.
// Pure logic, no ESP-IDF dependency: tested on the host.
#pragma once

#include <cstdint>

namespace core {

// MAX31856 register map (datasheet 19-7726). Write address = reg | 0x80.
namespace max31856 {
constexpr uint8_t kCR0 = 0x00;
constexpr uint8_t kCR1 = 0x01;
constexpr uint8_t kMASK = 0x02;
constexpr uint8_t kCJTO = 0x09;
constexpr uint8_t kCJTH = 0x0A;
constexpr uint8_t kCJTL = 0x0B;
constexpr uint8_t kLTCBH = 0x0C;
constexpr uint8_t kSR = 0x0F;
constexpr uint8_t kWrite = 0x80;

// CR0 bits
constexpr uint8_t kCR0_CMODE = 1 << 7;   // automatic conversion
constexpr uint8_t kCR0_1SHOT = 1 << 6;   // start one conversion
constexpr uint8_t kCR0_OC01 = 1 << 4;    // open-circuit detection, Rs < 5 kOhm
constexpr uint8_t kCR0_CJDIS = 1 << 3;   // internal CJ sensor off, CJTH/CJTL written by host
constexpr uint8_t kCR0_FAULTCLR = 1 << 1;
constexpr uint8_t kCR0_50HZ = 1 << 0;

// SR (fault status) bits
constexpr uint8_t kSR_CJRANGE = 1 << 7;
constexpr uint8_t kSR_TCRANGE = 1 << 6;
constexpr uint8_t kSR_CJHIGH = 1 << 5;
constexpr uint8_t kSR_CJLOW = 1 << 4;
constexpr uint8_t kSR_TCHIGH = 1 << 3;
constexpr uint8_t kSR_TCLOW = 1 << 2;
constexpr uint8_t kSR_OVUV = 1 << 1;
constexpr uint8_t kSR_OPEN = 1 << 0;

enum class TcType : uint8_t { B = 0, E = 1, J = 2, K = 3, N = 4, R = 5, S = 6, T = 7 };

// CR0 for one-shot use. cj_external: the host supplies the cold-junction temperature.
inline uint8_t cr0(bool start, bool cj_external) {
    return (start ? kCR0_1SHOT : 0) | kCR0_OC01 | (cj_external ? kCR0_CJDIS : 0) | kCR0_50HZ;
}
// CR1: averaging 1 sample, thermocouple type.
inline uint8_t cr1(TcType t) { return static_cast<uint8_t>(t) & 0x0F; }

// LTCBH:LTCBM:LTCBL -> degC. 19-bit signed value, LSB 2^-7 degC, left-aligned in 24 bits.
inline float decode_tc(uint8_t h, uint8_t m, uint8_t l) {
    int32_t raw = (static_cast<int32_t>(h) << 24) | (static_cast<int32_t>(m) << 16) |
                  (static_cast<int32_t>(l) << 8);
    return static_cast<float>(raw >> 13) / 128.0f;
}
// CJTH:CJTL <-> degC. 14-bit signed value, LSB 2^-6 degC, left-aligned in 16 bits.
inline float decode_cj(uint8_t h, uint8_t l) {
    int16_t raw = static_cast<int16_t>((static_cast<uint16_t>(h) << 8) | l);
    return static_cast<float>(raw >> 2) / 64.0f;
}
inline void encode_cj(float c, uint8_t* h, uint8_t* l) {
    if (c > 125.0f) c = 125.0f;
    if (c < -55.0f) c = -55.0f;
    int32_t v = static_cast<int32_t>(c * 64.0f + (c >= 0 ? 0.5f : -0.5f));
    uint16_t raw = static_cast<uint16_t>(static_cast<int16_t>(v * 4));
    *h = static_cast<uint8_t>(raw >> 8);
    *l = static_cast<uint8_t>(raw & 0xFC);
}
// Short text for the worst fault in SR, or nullptr if none.
const char* fault_text(uint8_t sr);
}  // namespace max31856

// Cold-junction temperature at terminal of channel n, interpolated along the terminal
// row between the top (U7) and bottom (U8) DS18B20. Either may be NaN (missing): then the
// other is used for all channels. Returns NaN if both are missing.
float cold_junction_at(int channel, float top_c, float bottom_c);

// Cold-junction reference chosen per channel (ChannelCfg::cj_ref): one of these two
// values, or the ROM of a DS18B20 probe (on J12). A ROM's low byte is the family code
// (0x28), so it is never 0 or 1.
constexpr uint64_t kCjBoard = 0;     // U7 and U8, interpolated along the terminal row
constexpr uint64_t kCjInternal = 1;  // the MAX31856's own sensor (measures the chip)

enum class CjSource : uint8_t { Internal, Board, Probe };

struct CjChoice {
    float c;       // value to write into the MAX31856; NaN = use its internal sensor
    CjSource src;
    bool ok;       // false: the configured reference has no reading -> no measurement
};

// probe_c: the reading of the DS18B20 that ref names (NaN if missing or failed).
// No fallback to another reference: a wrong cold junction is a wrong reading, off by
// several degrees without any sign of it. Board needs both U7 and U8.
CjChoice choose_cj(int channel, uint64_t ref, float top_c, float bottom_c, float probe_c);

}  // namespace core
