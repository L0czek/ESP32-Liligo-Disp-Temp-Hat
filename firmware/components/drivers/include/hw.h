// Hardware drivers for the T-Relay-8 + Disp-Temp hat (ESP-IDF).
// One header for the small set of chips on the board; each driver is a thin class.
#pragma once

#include <cstddef>
#include <cstdint>

#include "thermo.h"
#include "driver/i2c_master.h"
#include "driver/pulse_cnt.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace hw {

// ---------------------------------------------------------------- I2C bus
class I2cBus {
public:
    esp_err_t init();
    i2c_master_bus_handle_t handle() const { return bus_; }
    esp_err_t add(uint8_t addr, i2c_master_dev_handle_t* dev);
    bool probe(uint8_t addr);

private:
    i2c_master_bus_handle_t bus_ = nullptr;
};

// ---------------------------------------------------------------- relays
// Owned by the power task: nothing else switches relays.
namespace relays {
void init();  // all outputs low (also done in the 2nd-stage bootloader hook)
void set(int k, bool on);
void all_off();
bool get(int k);
}  // namespace relays

// ---------------------------------------------------------------- PCF8574A
// Mux address/enable outputs and four inputs. Every write keeps P4..P7 high.
class Pcf8574 {
public:
    esp_err_t init(I2cBus& bus, uint8_t addr);
    esp_err_t select_channel(int ch);  // mux on, channel 0..7
    esp_err_t mux_off();
    esp_err_t read(uint8_t* port);     // raw port
    uint8_t last_read() const { return last_; }

private:
    esp_err_t write(uint8_t out);
    i2c_master_dev_handle_t dev_ = nullptr;
    SemaphoreHandle_t lock_ = nullptr;
    uint8_t out_ = 0xFF;
    uint8_t last_ = 0xFF;
};

// ---------------------------------------------------------------- MAX31856
class Max31856 {
public:
    esp_err_t init();
    esp_err_t configure(core::max31856::TcType type);
    // Host cold-junction value (internal sensor off) or NaN = use the internal sensor.
    esp_err_t set_cold_junction(float c);
    esp_err_t start_one_shot();
    esp_err_t read_result(float* tc_c, float* cj_c, uint8_t* fault);
    esp_err_t clear_fault();
    esp_err_t read_reg(uint8_t reg, uint8_t* buf, size_t n);
    esp_err_t write_reg(uint8_t reg, uint8_t v);

private:
    spi_device_handle_t dev_ = nullptr;
    bool cj_external_ = false;
};

// ---------------------------------------------------------------- INA226
class Ina226 {
public:
    esp_err_t init(I2cBus& bus, uint8_t addr);
    // Shunt current (A, after gain correction), bus voltage (V) after the shunt.
    esp_err_t read(float* amps, float* volts);
    void set_gain(float g) { gain_ = g; }
    float gain() const { return gain_; }

private:
    esp_err_t rd16(uint8_t reg, uint16_t* v);
    esp_err_t wr16(uint8_t reg, uint16_t v);
    i2c_master_dev_handle_t dev_ = nullptr;
    float gain_ = 1.0f;
};

// ---------------------------------------------------------------- SH1106
class Sh1106 {
public:
    static constexpr int kW = 128, kH = 64, kPages = 8;
    esp_err_t init(I2cBus& bus, uint8_t addr);
    esp_err_t flush_page(int page, const uint8_t* data128);
    esp_err_t set_contrast(uint8_t c);
    esp_err_t set_on(bool on);
    esp_err_t set_rotated(bool r);

private:
    esp_err_t cmd(const uint8_t* c, size_t n);
    i2c_master_dev_handle_t dev_ = nullptr;
};

// ---------------------------------------------------------------- front panel input
// Encoder through PCNT; push button polled (IO39 erratum); CON/BAK read from the PCF8574.
class Encoder {
public:
    esp_err_t init();
    int take_detents();  // detents turned since the last call (signed)

private:
    pcnt_unit_handle_t unit_ = nullptr;
    int last_count_ = 0;
    int residue_ = 0;
};

}  // namespace hw
