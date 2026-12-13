// Bootloader hook: relay outputs low as early as possible after reset.
// Keep this list in sync with board::kRelayGpio (components/board/include/board.h).
// Before this runs (ROM boot, ~100 ms) the pins float with their reset pulls:
// IO5 has an internal pull-up at reset. Check on the bench whether K8 twitches.
#include "esp_rom_gpio.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

void bootloader_hooks_include(void) {}

void bootloader_before_init(void) {
    static const int pins[] = {33, 32, 13, 12, 21, 19, 18, 5};
    for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        esp_rom_gpio_pad_select_gpio(pins[i]);
        gpio_ll_set_level(&GPIO, pins[i], 0);
        gpio_ll_output_enable(&GPIO, pins[i]);
    }
}
