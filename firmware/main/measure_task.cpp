// Measurement: thermocouple sweep through the muxes (one MAX31856), and the 1-Wire
// DS18B20s that give the cold-junction temperature along the terminal row.
#include <cmath>

#include "app.h"
#include "ds18b20.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "onewire_bus.h"

namespace app {

static const char* TAG = "measure";
using namespace core::max31856;

// ------------------------------------------------------------------ thermocouples
static void measure_channel(int n, uint8_t type, float cj) {
    static uint8_t s_type = 0xFF;
    bool ok = g_pcf.select_channel(n) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(board::kMuxSettleMs) + 1);  // >= 2 ms input settling
    if (ok && type != s_type) {
        ok = g_max.configure(static_cast<TcType>(type)) == ESP_OK;
        if (ok) s_type = type;
    }
    if (ok) ok = g_max.set_cold_junction(cj) == ESP_OK;
    if (ok) ok = g_max.start_one_shot() == ESP_OK;
    bool ready = false;
    if (ok) {
        // ~150-200 ms per conversion; /DRDY comes through the PCF8574 (P6, active low).
        for (int i = 0; i < 60 && !ready; ++i) {
            vTaskDelay(pdMS_TO_TICKS(5));
            uint8_t port = 0xFF;
            if (g_pcf.read(&port) == ESP_OK && !(port & board::pcf::kDrdy)) ready = true;
        }
    }
    float tc = NAN, cjr = NAN;
    uint8_t sr = 0;
    if (ready) ok = g_max.read_result(&tc, &cjr, &sr) == ESP_OK;
    if (sr) g_max.clear_fault();

    Guard g;
    ChannelLive& c = g_live.ch[n];
    c.no_drdy = ok && !ready;
    c.fault = ready && ok ? sr : 0;
    c.cj_c = std::isnan(cj) ? NAN : cjr;
    g_live.tc_ok = ok && ready;
    if (ok && ready && !(sr & (kSR_OPEN | kSR_OVUV | kSR_TCRANGE))) {
        c.temp_c = tc;
        c.t_ms = now_ms();
        c.valid = true;
    } else if (!ok) {
        c.valid = false;
    }
}

static void tc_task(void*) {
    esp_task_wdt_add(nullptr);
    while (true) {
        bool any = false;
        for (int n = 0; n < kN; ++n) {
            esp_task_wdt_reset();
            bool en;
            uint8_t type;
            float top, bottom;
            {
                Guard g;
                en = g_cfg.ch[n].enabled || g_live.service;
                type = g_cfg.ch[n].tc_type;
                top = g_live.cj_top;
                bottom = g_live.cj_bottom;
            }
            if (!en) {
                Guard g;
                g_live.ch[n].valid = false;
                g_live.ch[n].temp_c = NAN;
                continue;
            }
            any = true;
            measure_channel(n, type, core::cold_junction_at(n, top, bottom));
        }
        if (!any) {
            g_pcf.mux_off();
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}

// ------------------------------------------------------------------ 1-Wire
static onewire_bus_handle_t s_bus = nullptr;
static ds18b20_device_handle_t s_dev[8];
static int s_ndev = 0;

static void ow_scan() {
    for (int i = 0; i < s_ndev; ++i) ds18b20_del_device(s_dev[i]);
    s_ndev = 0;
    onewire_device_iter_handle_t it = nullptr;
    if (onewire_new_device_iter(s_bus, &it) != ESP_OK) return;
    onewire_device_t dev;
    while (s_ndev < 8 && onewire_device_iter_get_next(it, &dev) == ESP_OK) {
        ds18b20_config_t cfg = {};
        if (ds18b20_new_device_from_enumeration(&dev, &cfg, &s_dev[s_ndev]) == ESP_OK) {
            ds18b20_set_resolution(s_dev[s_ndev], DS18B20_RESOLUTION_12B);
            ++s_ndev;
        }
    }
    onewire_del_device_iter(it);
    ESP_LOGI(TAG, "1-Wire: %d DS18B20 found", s_ndev);
}

static void ow_task(void*) {
    onewire_bus_config_t bc = {};
    bc.bus_gpio_num = board::kOneWireGpio;
    bc.flags.en_pull_up = false;  // R12 4.7k on the hat
    onewire_bus_rmt_config_t rc = {};
    rc.max_rx_bytes = 10;
    if (onewire_new_bus_rmt(&bc, &rc, &s_bus) != ESP_OK) {
        ESP_LOGE(TAG, "1-Wire bus init failed");
        vTaskDelete(nullptr);
    }
    esp_task_wdt_add(nullptr);
    ow_scan();
    uint32_t last_scan = now_ms();
    while (true) {
        esp_task_wdt_reset();
        if (s_ndev == 0 && now_ms() - last_scan > 30000) {  // J12 probe plugged in later
            ow_scan();
            last_scan = now_ms();
        }
        if (s_ndev == 0) {
            Guard g;
            g_live.ow_count = 0;
            g_live.cj_top = g_live.cj_bottom = NAN;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        ds18b20_trigger_temperature_conversion_for_all(s_bus);  // blocks ~800 ms
        esp_task_wdt_reset();
        OwSensor s[8];
        for (int i = 0; i < s_ndev; ++i) {
            onewire_device_address_t a = 0;
            ds18b20_get_device_address(s_dev[i], &a);
            s[i].rom = a;
            s[i].ok = ds18b20_get_temperature(s_dev[i], &s[i].c) == ESP_OK;
            if (!s[i].ok) s[i].c = NAN;
        }
        Guard g;
        g_live.ow_count = s_ndev;
        float top = NAN, bottom = NAN, sum = 0;
        int nsum = 0;
        for (int i = 0; i < s_ndev; ++i) {
            g_live.ow[i] = s[i];
            if (!s[i].ok) continue;
            if (s[i].rom == g_cfg.cj_top_rom) top = s[i].c;
            if (s[i].rom == g_cfg.cj_bottom_rom) bottom = s[i].c;
            sum += s[i].c;
            ++nsum;
        }
        // Unassigned: with exactly two sensors (U7 + U8, no J12 probes) use their mean
        // for the whole row until "cj top/bottom" is set from the console.
        if (g_cfg.cj_top_rom == 0 && g_cfg.cj_bottom_rom == 0 && nsum == 2 && s_ndev == 2)
            top = bottom = sum / 2;
        g_live.cj_top = top;
        g_live.cj_bottom = bottom;
    }
}

void start_measure_tasks() {
    xTaskCreatePinnedToCore(tc_task, "tc", 4096, nullptr, 8, nullptr, 1);
    xTaskCreatePinnedToCore(ow_task, "1wire", 4096, nullptr, 6, nullptr, 1);
}

}  // namespace app
