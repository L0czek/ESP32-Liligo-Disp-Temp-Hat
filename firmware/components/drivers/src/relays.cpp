#include "board.h"
#include "driver/gpio.h"
#include "hw.h"

namespace hw::relays {

static bool s_state[board::kChannels];

void init() {
    for (int k = 0; k < board::kChannels; ++k) {
        const auto pin = static_cast<gpio_num_t>(board::kRelayGpio[k]);
        gpio_set_level(pin, 0);  // level first, then enable the driver: no glitch
        gpio_config_t c = {};
        c.pin_bit_mask = 1ULL << pin;
        c.mode = GPIO_MODE_OUTPUT;
        c.pull_up_en = GPIO_PULLUP_DISABLE;
        c.pull_down_en = GPIO_PULLDOWN_DISABLE;
        c.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&c);
        gpio_set_level(pin, 0);
        s_state[k] = false;
    }
}

void set(int k, bool on) {
    if (k < 0 || k >= board::kChannels) return;
    gpio_set_level(static_cast<gpio_num_t>(board::kRelayGpio[k]), on ? 1 : 0);
    s_state[k] = on;
}

void all_off() {
    for (int k = 0; k < board::kChannels; ++k) set(k, false);
}

bool get(int k) { return k >= 0 && k < board::kChannels && s_state[k]; }

}  // namespace hw::relays
