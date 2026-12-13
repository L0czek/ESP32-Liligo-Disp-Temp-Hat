// T-Relay-8 + Disp-Temp hat firmware: entry point.
// Order matters: relays off first, then settings, buses and chips, then the tasks.
// A missing chip is logged and its function disabled; it never stops the boot, and
// without the INA226 no heater can turn on (the power manager needs its readings).
#include "app.h"
#include "esp_log.h"

using namespace app;

static const char* TAG = "main";

static void check(const char* what, esp_err_t e, bool* flag = nullptr) {
    if (flag) *flag = (e == ESP_OK);
    if (e == ESP_OK)
        ESP_LOGI(TAG, "%s ok", what);
    else
        ESP_LOGE(TAG, "%s FAILED: %s", what, esp_err_to_name(e));
}

extern "C" void app_main(void) {
    hw::relays::init();  // already low since the bootloader hook; now driven by the app
    settings_load();

    bool ok = false;
    check("I2C bus", g_i2c.init(), &ok);
    bool pcf = false, ina = false, oled = false, tc = false;
    // The BOM says PCF8574A (0x38); a plain PCF8574 (0x20) is the same chip at another address.
    const uint8_t pcf_addr =
        g_i2c.probe(board::kAddrPcf8574a) ? board::kAddrPcf8574a : board::kAddrPcf8574;
    ESP_LOGI(TAG, "I/O expander at 0x%02x", pcf_addr);
    check("PCF8574(A) (mux, buttons)", g_pcf.init(g_i2c, pcf_addr), &pcf);
    check("INA226 (heater power)", g_ina.init(g_i2c, board::kAddrIna226), &ina);
    check("SH1106 (panel display)", g_oled.init(g_i2c, board::kAddrSh1106), &oled);
    check("MAX31856 SPI", g_max.init(), &tc);
    if (tc) check("MAX31856 (thermocouples)", g_max.configure(core::max31856::TcType::K), &tc);
    bool enc = false;
    check("encoder (PCNT)", g_enc.init(), &enc);
    {
        Guard g;
        g_live.pcf_ok = pcf;
        g_live.ina_ok = ina;
        g_live.display_ok = oled;
        g_live.tc_ok = tc;
    }
    if (!ina) post_alarm(-1, "HARDWARE", "INA226 missing", "Heating disabled");
    if (!pcf) post_alarm(-1, "HARDWARE", "PCF8574A missing", "No thermocouples");
    if (!tc) post_alarm(-1, "HARDWARE", "MAX31856 missing", "No thermocouples");

    start_power_task();
    if (pcf) start_measure_tasks();
    start_ui_task();
    start_web();
    start_console();
    ESP_LOGI(TAG, "running; all channels start in mode OFF");
}
