#include <cstring>

#include "hw.h"

namespace hw {

namespace {
constexpr uint8_t kCtrlCmd = 0x00;
constexpr uint8_t kCtrlData = 0x40;
constexpr int kColOffset = 2;  // SH1106 RAM is 132 columns; the 128 visible start at 2
}  // namespace

esp_err_t Sh1106::cmd(const uint8_t* c, size_t n) {
    uint8_t buf[16];
    if (n + 1 > sizeof(buf)) return ESP_ERR_INVALID_SIZE;
    buf[0] = kCtrlCmd;
    std::memcpy(buf + 1, c, n);
    return i2c_master_transmit(dev_, buf, n + 1, 50);
}

esp_err_t Sh1106::init(I2cBus& bus, uint8_t addr) {
    esp_err_t e = bus.add(addr, &dev_);
    if (e != ESP_OK) return e;
    static const uint8_t seq[] = {
        0xAE,        // display off
        0xD5, 0x80,  // clock divide
        0xA8, 0x3F,  // multiplex 64
        0xD3, 0x00,  // display offset
        0x40,        // start line 0
        0xAD, 0x8B,  // DC-DC on
        0xA1,        // segment remap
        0xC8,        // COM scan descending
        0xDA, 0x12,  // COM pins
        0x81, 0x80,  // contrast
        0xD9, 0x22,  // pre-charge
        0xDB, 0x35,  // VCOMH
        0xA4,        // follow RAM
        0xA6,        // normal (not inverted)
    };
    for (size_t i = 0; i < sizeof(seq);) {
        // Send multi-byte commands together.
        size_t n = (seq[i] == 0xD5 || seq[i] == 0xA8 || seq[i] == 0xD3 || seq[i] == 0xAD ||
                    seq[i] == 0xDA || seq[i] == 0x81 || seq[i] == 0xD9 || seq[i] == 0xDB)
                       ? 2
                       : 1;
        e = cmd(seq + i, n);
        if (e != ESP_OK) return e;
        i += n;
    }
    uint8_t zero[kW] = {};
    for (int p = 0; p < kPages; ++p) flush_page(p, zero);
    return set_on(true);
}

esp_err_t Sh1106::flush_page(int page, const uint8_t* data128) {
    const uint8_t addr[3] = {static_cast<uint8_t>(0xB0 | page),
                             static_cast<uint8_t>(0x00 | (kColOffset & 0x0F)),
                             static_cast<uint8_t>(0x10 | (kColOffset >> 4))};
    esp_err_t e = cmd(addr, 3);
    if (e != ESP_OK) return e;
    uint8_t buf[kW + 1];
    buf[0] = kCtrlData;
    std::memcpy(buf + 1, data128, kW);
    return i2c_master_transmit(dev_, buf, sizeof(buf), 50);
}

esp_err_t Sh1106::set_contrast(uint8_t c) {
    const uint8_t s[2] = {0x81, c};
    return cmd(s, 2);
}

esp_err_t Sh1106::set_on(bool on) {
    const uint8_t s = on ? 0xAF : 0xAE;
    return cmd(&s, 1);
}

esp_err_t Sh1106::set_rotated(bool r) {
    const uint8_t s[2] = {static_cast<uint8_t>(r ? 0xA0 : 0xA1), static_cast<uint8_t>(r ? 0xC0 : 0xC8)};
    return cmd(s, 2);
}

}  // namespace hw
