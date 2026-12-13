#include "board.h"
#include "hw.h"

namespace hw {

using namespace board::pcf;

esp_err_t Pcf8574::init(I2cBus& bus, uint8_t addr) {
    lock_ = xSemaphoreCreateMutex();
    esp_err_t e = bus.add(addr, &dev_);
    if (e != ESP_OK) return e;
    return mux_off();
}

esp_err_t Pcf8574::write(uint8_t out) {
    out |= kInputs;  // quasi-bidirectional: inputs must be written high
    xSemaphoreTake(lock_, portMAX_DELAY);
    esp_err_t e = i2c_master_transmit(dev_, &out, 1, 20);
    if (e == ESP_OK) out_ = out;
    xSemaphoreGive(lock_);
    return e;
}

esp_err_t Pcf8574::select_channel(int ch) {
    // P3 low enables the muxes (inverted by U5); P0..P2 = channel.
    return write(static_cast<uint8_t>(ch & kMuxAddrMask));
}

esp_err_t Pcf8574::mux_off() { return write(kMuxDisable); }

esp_err_t Pcf8574::read(uint8_t* port) {
    xSemaphoreTake(lock_, portMAX_DELAY);
    esp_err_t e = i2c_master_receive(dev_, port, 1, 20);
    if (e == ESP_OK) last_ = *port;
    xSemaphoreGive(lock_);
    return e;
}

}  // namespace hw
