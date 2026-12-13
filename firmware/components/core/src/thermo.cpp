#include "thermo.h"

#include <cmath>

#include "board.h"

namespace core {

const char* max31856::fault_text(uint8_t sr) {
    if (sr & kSR_OPEN) return "OPEN";
    if (sr & kSR_OVUV) return "OV/UV";
    if (sr & kSR_TCRANGE) return "TC RANGE";
    if (sr & kSR_CJRANGE) return "CJ RANGE";
    if (sr & (kSR_TCHIGH | kSR_TCLOW)) return "TC LIMIT";
    if (sr & (kSR_CJHIGH | kSR_CJLOW)) return "CJ LIMIT";
    return nullptr;
}

float cold_junction_at(int channel, float top_c, float bottom_c) {
    const bool top_ok = !std::isnan(top_c), bot_ok = !std::isnan(bottom_c);
    if (!top_ok && !bot_ok) return NAN;
    if (!top_ok) return bottom_c;
    if (!bot_ok) return top_c;
    const float y = board::kTerminalY0 + channel * board::kTerminalPitch;
    const float t = (y - board::kCjTopY) / (board::kCjBottomY - board::kCjTopY);
    return top_c + t * (bottom_c - top_c);
}

CjChoice choose_cj(int channel, uint64_t ref, float top_c, float bottom_c, float probe_c) {
    if (ref == kCjInternal) return {NAN, CjSource::Internal, true};
    if (ref != kCjBoard) return {probe_c, CjSource::Probe, !std::isnan(probe_c)};
    if (std::isnan(top_c) || std::isnan(bottom_c)) return {NAN, CjSource::Board, false};
    return {cold_junction_at(channel, top_c, bottom_c), CjSource::Board, true};
}

}  // namespace core
