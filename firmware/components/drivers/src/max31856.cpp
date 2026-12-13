#include <cmath>
#include <cstring>

#include "board.h"
#include "hw.h"

namespace hw {

using namespace core::max31856;

esp_err_t Max31856::init() {
    spi_bus_config_t bus = {};
    bus.mosi_io_num = board::kSpiMosi;
    bus.miso_io_num = board::kSpiMiso;
    bus.sclk_io_num = board::kSpiSck;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 16;
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (e != ESP_OK) return e;
    spi_device_interface_config_t dev = {};
    dev.mode = 1;                    // CPOL 0, CPHA 1 (mode 3 also allowed)
    dev.clock_speed_hz = 1000000;    // chip allows 5 MHz; long-ish tracks, keep it slow
    dev.spics_io_num = board::kTcCs;
    dev.queue_size = 1;
    dev.cs_ena_pretrans = 1;
    dev.cs_ena_posttrans = 1;
    return spi_bus_add_device(SPI2_HOST, &dev, &dev_);
}

esp_err_t Max31856::read_reg(uint8_t reg, uint8_t* buf, size_t n) {
    uint8_t tx[8] = {}, rx[8] = {};
    if (n > sizeof(tx) - 1) return ESP_ERR_INVALID_SIZE;
    tx[0] = reg & 0x7F;
    spi_transaction_t t = {};
    t.length = 8 * (n + 1);
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    esp_err_t e = spi_device_polling_transmit(dev_, &t);
    if (e == ESP_OK) std::memcpy(buf, rx + 1, n);
    return e;
}

esp_err_t Max31856::write_reg(uint8_t reg, uint8_t v) {
    uint8_t tx[2] = {static_cast<uint8_t>(reg | kWrite), v};
    spi_transaction_t t = {};
    t.length = 16;
    t.tx_buffer = tx;
    return spi_device_polling_transmit(dev_, &t);
}

esp_err_t Max31856::configure(TcType type) {
    esp_err_t e = write_reg(kCR0, cr0(false, cj_external_));
    if (e == ESP_OK) e = write_reg(kCR1, cr1(type));
    if (e == ESP_OK) e = write_reg(kMASK, 0x00);  // all faults assert /FAULT
    // Read back CR1 to detect a missing chip (MISO floating reads 0xFF or 0x00).
    uint8_t v = 0;
    if (e == ESP_OK) e = read_reg(kCR1, &v, 1);
    if (e == ESP_OK && v != cr1(type)) e = ESP_ERR_NOT_FOUND;
    return e;
}

esp_err_t Max31856::set_cold_junction(float c) {
    const bool ext = !std::isnan(c);
    esp_err_t e = ESP_OK;
    if (ext != cj_external_) {
        cj_external_ = ext;
        e = write_reg(kCR0, cr0(false, cj_external_));
    }
    if (e == ESP_OK && ext) {
        uint8_t h, l;
        encode_cj(c, &h, &l);
        e = write_reg(kCJTH, h);
        if (e == ESP_OK) e = write_reg(kCJTL, l);
    }
    return e;
}

esp_err_t Max31856::start_one_shot() { return write_reg(kCR0, cr0(true, cj_external_)); }

esp_err_t Max31856::read_result(float* tc_c, float* cj_c, uint8_t* fault) {
    // CJTH, CJTL, LTCBH, LTCBM, LTCBL, SR are consecutive (0x0A..0x0F).
    uint8_t r[6];
    esp_err_t e = read_reg(kCJTH, r, sizeof(r));
    if (e != ESP_OK) return e;
    *cj_c = decode_cj(r[0], r[1]);
    *tc_c = decode_tc(r[2], r[3], r[4]);
    *fault = r[5];
    return ESP_OK;
}

esp_err_t Max31856::clear_fault() {
    return write_reg(kCR0, cr0(false, cj_external_) | kCR0_FAULTCLR);
}

}  // namespace hw
