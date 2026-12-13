#include "board.h"
#include "hw.h"

namespace hw {

esp_err_t I2cBus::init() {
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = I2C_NUM_0;
    cfg.sda_io_num = static_cast<gpio_num_t>(board::kI2cSda);
    cfg.scl_io_num = static_cast<gpio_num_t>(board::kI2cScl);
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    cfg.flags.enable_internal_pullup = false;  // R4/R5 4.7k on the hat + 10k on the panel
    return i2c_new_master_bus(&cfg, &bus_);
}

esp_err_t I2cBus::add(uint8_t addr, i2c_master_dev_handle_t* dev) {
    i2c_device_config_t d = {};
    d.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    d.device_address = addr;
    d.scl_speed_hz = board::kI2cHz;
    return i2c_master_bus_add_device(bus_, &d, dev);
}

bool I2cBus::probe(uint8_t addr) { return i2c_master_probe(bus_, addr, 20) == ESP_OK; }

}  // namespace hw
