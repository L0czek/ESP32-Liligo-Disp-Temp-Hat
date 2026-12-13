#include "board.h"
#include "hw.h"

namespace hw {

namespace {
constexpr uint8_t kConfig = 0x00, kShunt = 0x01, kBus = 0x02, kMfr = 0xFE;
// AVG = 4 (001), VBUSCT = 1.1 ms (100), VSHCT = 1.1 ms (100), continuous shunt + bus (111).
// A new averaged result every 4 * 2.2 ms = 8.8 ms.
constexpr uint16_t kConfigValue = 0x4000 | (0b001 << 9) | (0b100 << 6) | (0b100 << 3) | 0b111;
constexpr float kShuntLsbV = 2.5e-6f;
constexpr float kBusLsbV = 1.25e-3f;
}  // namespace

esp_err_t Ina226::rd16(uint8_t reg, uint16_t* v) {
    uint8_t b[2];
    esp_err_t e = i2c_master_transmit_receive(dev_, &reg, 1, b, 2, 20);
    if (e == ESP_OK) *v = static_cast<uint16_t>(b[0] << 8 | b[1]);
    return e;
}

esp_err_t Ina226::wr16(uint8_t reg, uint16_t v) {
    uint8_t b[3] = {reg, static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
    return i2c_master_transmit(dev_, b, 3, 20);
}

esp_err_t Ina226::init(I2cBus& bus, uint8_t addr) {
    esp_err_t e = bus.add(addr, &dev_);
    if (e != ESP_OK) return e;
    uint16_t id = 0;
    e = rd16(kMfr, &id);
    if (e != ESP_OK) return e;
    if (id != 0x5449) return ESP_ERR_NOT_FOUND;  // "TI"
    return wr16(kConfig, kConfigValue);
}

esp_err_t Ina226::read(float* amps, float* volts) {
    uint16_t sh = 0, bv = 0;
    esp_err_t e = rd16(kShunt, &sh);
    if (e == ESP_OK) e = rd16(kBus, &bv);
    if (e != ESP_OK) return e;
    *amps = static_cast<int16_t>(sh) * kShuntLsbV / board::kShuntOhm * gain_;
    *volts = bv * kBusLsbV;
    return ESP_OK;
}

}  // namespace hw
