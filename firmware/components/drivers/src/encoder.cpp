#include "board.h"
#include "hw.h"

namespace hw {

namespace {
constexpr int kCountsPerDetent = 4;  // EC11; check on the real panel (UI.md open points)
constexpr int kLimit = 10000;
}  // namespace

esp_err_t Encoder::init() {
    pcnt_unit_config_t ucfg = {};
    ucfg.low_limit = -kLimit;
    ucfg.high_limit = kLimit;
    ucfg.flags.accum_count = 1;  // keep counting past the limits
    esp_err_t e = pcnt_new_unit(&ucfg, &unit_);
    if (e != ESP_OK) return e;
    pcnt_glitch_filter_config_t f = {};
    f.max_glitch_ns = 10000;  // panel RC already filters; this drops residual spikes
    pcnt_unit_set_glitch_filter(unit_, &f);

    pcnt_chan_config_t ca = {};
    ca.edge_gpio_num = board::kEncoderA;
    ca.level_gpio_num = board::kEncoderB;
    pcnt_channel_handle_t cha = nullptr, chb = nullptr;
    e = pcnt_new_channel(unit_, &ca, &cha);
    if (e != ESP_OK) return e;
    pcnt_chan_config_t cb = {};
    cb.edge_gpio_num = board::kEncoderB;
    cb.level_gpio_num = board::kEncoderA;
    e = pcnt_new_channel(unit_, &cb, &chb);
    if (e != ESP_OK) return e;
    // Full quadrature decoding (4 counts per cycle).
    pcnt_channel_set_edge_action(cha, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    pcnt_channel_set_level_action(cha, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_channel_set_edge_action(chb, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(chb, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    pcnt_unit_add_watch_point(unit_, kLimit);
    pcnt_unit_add_watch_point(unit_, -kLimit);
    pcnt_unit_enable(unit_);
    pcnt_unit_clear_count(unit_);
    return pcnt_unit_start(unit_);
}

int Encoder::take_detents() {
    int c = 0;
    if (pcnt_unit_get_count(unit_, &c) != ESP_OK) return 0;
    residue_ += c - last_count_;
    last_count_ = c;
    const int d = residue_ / kCountsPerDetent;
    residue_ -= d * kCountsPerDetent;
    return d;
}

}  // namespace hw
