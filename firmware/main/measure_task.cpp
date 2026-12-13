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
// One MAX31856 behind a mux: the chip keeps its state across channel switches, and a
// conversion that does not finish where it started continues on the next channel. Rule:
// a result is reported only for the channel its conversion was started on; a conversion
// left unfinished is completed on the next channel and discarded.
//
// The usual case is an empty input (no thermocouple), which never gives /DRDY. The
// open-circuit test drives a small current into the input; with nothing connected T+
// rises above VDD, the MAX31856 flags OPEN/OVUV and suspends the conversion ("Conversions
// are suspended while the OVUV fault is present and will resume when the fault is
// removed"). When the mux then moves on, the suspended conversion resumes on the next
// channel and reports the empty one's OPEN. So:
//  - an empty channel is recognised by /FAULT with OPEN/OVUV, without waiting for /DRDY;
//  - a conversion left suspended is finished on the next channel and its result discarded.
//    Only /DRDY counts then: SR keeps the old OPEN until an open-circuit test passes.
// Measured on the board: empty input -> OPEN after ~22 ms and no /DRDY; connected input ->
// /DRDY after 184 ms (datasheet: 169..185 ms at 50 Hz, -25 ms with the internal CJ sensor
// off, + up to 44 ms for the OCFAULT=01 test).
constexpr uint32_t kTcTimeoutMs = 300;
// A failed reading (no answer, OPEN, ...) is reported only on the 3rd in a row: one wobble
// of a loose plug must not latch the heater OFF. Until then the last good reading stays
// (its age still counts towards "stale") and control holds the heater off. 3 sweeps of 8
// channels take ~5 s at most, about the default stale limit.
constexpr uint8_t kTcMissesToReport = 3;

enum class Conv { Ready, Empty, Timeout };

// The MAX31856 is not reset with the ESP32, so a conversion may be left over from before.
static bool s_pending = true;  // a one-shot was started and its result never read
static uint8_t s_type = 0xFF;  // thermocouple type the MAX31856 is configured for

// 0xFF is what a missing chip (MISO high) reads, not a status.
static bool open_or_ovuv(uint8_t* sr) {
    return g_max.read_reg(kSR, sr, 1) == ESP_OK && *sr != 0xFF && (*sr & (kSR_OPEN | kSR_OVUV));
}

// Waits for /DRDY (PCF8574 P6). early_empty: give up as soon as /FAULT (P7) shows the input
// is empty, instead of only at the timeout. Only for a conversion started on this channel:
// it follows a finished one (OPEN cleared) or a restart with SR clear, so OPEN is this
// input's. *sr gets the status register when Empty.
static Conv wait_conversion(bool early_empty, uint8_t* sr) {
    const uint32_t t0 = now_ms();
    while (now_ms() - t0 < kTcTimeoutMs) {
        vTaskDelay(pdMS_TO_TICKS(5));
        uint8_t port = 0xFF;
        if (g_pcf.read(&port) != ESP_OK) continue;
        if (!(port & board::pcf::kDrdy)) return Conv::Ready;
        if (early_empty && !(port & board::pcf::kFault) && open_or_ovuv(sr))
            return Conv::Empty;
    }
    return open_or_ovuv(sr) ? Conv::Empty : Conv::Timeout;
}

static void measure_channel(int n, uint8_t type, const core::CjChoice& cjc) {
    const float cj = cjc.c;
    bool ok = g_pcf.select_channel(n) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(board::kMuxSettleMs) + 1);  // >= 2 ms input settling
    Conv conv = Conv::Timeout;
    uint8_t sr = 0;
    float tc = NAN, cjr = NAN;
    if (ok && s_pending) {
        conv = wait_conversion(false, &sr);
        if (conv == Conv::Ready) {
            ok = g_max.read_result(&tc, &cjr, &sr) == ESP_OK;  // discarded; releases /DRDY
            s_pending = !ok;
        } else if (conv == Conv::Timeout) {
            // Neither a result nor an empty input: no conversion is running after all, or the
            // chip does not answer. Start over (configure() also checks the chip is there).
            s_pending = false;
            s_type = 0xFF;
        }
    }
    if (ok && !s_pending) {
        if (type != s_type) {
            ok = g_max.configure(static_cast<TcType>(type)) == ESP_OK;
            s_type = ok ? type : 0xFF;
        }
        if (ok) ok = g_max.set_cold_junction(cj) == ESP_OK;
        if (ok) ok = g_max.start_one_shot() == ESP_OK;
        if (ok) {
            s_pending = true;
            sr = 0;
            conv = wait_conversion(true, &sr);
            if (conv == Conv::Ready) {
                ok = g_max.read_result(&tc, &cjr, &sr) == ESP_OK;
                s_pending = !ok;
            }
        }
    }
    const bool ready = ok && conv == Conv::Ready;

    Guard g;
    ChannelLive& c = g_live.ch[n];
    c.cj_src = cjc.src;
    c.cj_missing = false;
    // The cold-junction temperature in use: known before the conversion for U7/U8 and probes
    // (shown even while the thermocouple reads OPEN); the chip's own sensor only after one.
    c.cj_c = cjc.src == core::CjSource::Internal ? cjr : cj;
    g_live.tc_ok = ok && conv != Conv::Timeout;
    const bool good = ready && !(sr & (kSR_OPEN | kSR_OVUV | kSR_TCRANGE));
    if (!good && c.valid && c.misses + 1 < kTcMissesToReport) {
        ++c.misses;  // keep the last reading and its time; control holds the heater off
        return;
    }
    c.misses = 0;
    c.no_drdy = ok && conv == Conv::Timeout;
    c.fault = ok && conv != Conv::Timeout ? sr : 0;
    if (good) {
        c.temp_c = tc;
        c.t_ms = now_ms();
        c.valid = true;
    } else {
        // No usable reading: do not keep showing the last one. (Control already trips
        // on c.fault / c.no_drdy.)
        c.valid = false;
        c.temp_c = NAN;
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
            core::CjChoice cj;
            {
                Guard g;
                en = g_cfg.ch[n].enabled || g_live.service;
                type = g_cfg.ch[n].tc_type;
                const uint64_t ref = g_cfg.ch[n].cj_ref;
                float probe = NAN;
                for (int i = 0; i < g_live.ow_count; ++i)
                    if (g_live.ow[i].rom == ref && g_live.ow[i].ok) probe = g_live.ow[i].c;
                cj = core::choose_cj(n, ref, g_live.cj_top, g_live.cj_bottom, probe);
            }
            if (!en || !cj.ok) {
                Guard g;
                ChannelLive& c = g_live.ch[n];
                c.valid = false;
                c.temp_c = NAN;
                c.cj_c = NAN;
                c.cj_src = cj.src;
                c.cj_missing = en;  // control trips on it like on a thermocouple fault
                continue;
            }
            any = true;
            measure_channel(n, type, cj);
        }
        if (!any) {
            g_pcf.mux_off();
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
}

// ------------------------------------------------------------------ 1-Wire
static onewire_bus_handle_t s_bus = nullptr;
static ds18b20_device_handle_t s_dev[kOwMax];
// A failed read keeps the sensor's last good value this long. A cold junction moves slowly,
// and without this one CRC error would be NO CJ and stop the heater (no fallback).
constexpr uint32_t kOwHoldMs = 10000;
static int s_ndev = 0;

// Failed reads per sensor since boot, kept by ROM so they survive rescans.
static uint64_t s_fail_rom[2 * kOwMax];
static uint32_t s_fail_n[2 * kOwMax];
static uint32_t count_fail(uint64_t rom, bool failed) {
    int free_slot = -1;
    for (int i = 0; i < 2 * kOwMax; ++i) {
        if (s_fail_rom[i] == rom) return s_fail_n[i] += failed ? 1 : 0;
        if (free_slot < 0 && s_fail_rom[i] == 0) free_slot = i;
    }
    if (free_slot < 0) return failed ? 1 : 0;
    s_fail_rom[free_slot] = rom;
    return s_fail_n[free_slot] = failed ? 1 : 0;
}

static void ow_scan() {
    for (int i = 0; i < s_ndev; ++i) ds18b20_del_device(s_dev[i]);
    s_ndev = 0;
    onewire_device_iter_handle_t it = nullptr;
    if (onewire_new_device_iter(s_bus, &it) != ESP_OK) return;
    onewire_device_t dev;
    while (s_ndev < kOwMax && onewire_device_iter_get_next(it, &dev) == ESP_OK) {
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
    bool read_failed = false;
    while (true) {
        esp_task_wdt_reset();
        // Probes on J12 come and go: rescan every 30 s, and soon after a failed read
        // (unplugged probe) so its channels fall back and a replacement is found.
        const uint32_t since = now_ms() - last_scan;
        if (since > 30000 || (read_failed && since > 5000)) {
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
        OwSensor s[kOwMax];
        read_failed = false;
        for (int i = 0; i < s_ndev; ++i) {
            onewire_device_address_t a = 0;
            ds18b20_get_device_address(s_dev[i], &a);
            s[i].rom = a;
            s[i].ok = ds18b20_get_temperature(s_dev[i], &s[i].c) == ESP_OK;
            s[i].t_ms = now_ms();
            if (!s[i].ok) {
                s[i].c = NAN;
                read_failed = true;
            }
        }
        uint32_t fails[kOwMax];
        for (int i = 0; i < s_ndev; ++i) fails[i] = count_fail(s[i].rom, !s[i].ok);
        Guard g;
        for (int i = 0; i < s_ndev; ++i) {
            if (s[i].ok) continue;
            for (int j = 0; j < g_live.ow_count; ++j) {
                const OwSensor& prev = g_live.ow[j];
                if (prev.rom == s[i].rom && prev.ok && now_ms() - prev.t_ms < kOwHoldMs) s[i] = prev;
            }
        }
        g_live.ow_count = s_ndev;
        float top = NAN, bottom = NAN, sum = 0;
        int nboard = 0, nsum = 0;
        for (int i = 0; i < s_ndev; ++i) {
            s[i].fails = fails[i];  // also over a held reading
            g_live.ow[i] = s[i];
            bool probe = false;  // assigned to a channel: an external probe, not U7/U8
            for (const ChannelCfg& cc : g_cfg.ch) probe |= cc.cj_ref == s[i].rom;
            if (probe) continue;
            ++nboard;
            if (!s[i].ok) continue;
            if (s[i].rom == g_cfg.cj_top_rom) top = s[i].c;
            if (s[i].rom == g_cfg.cj_bottom_rom) bottom = s[i].c;
            sum += s[i].c;
            ++nsum;
        }
        // U7/U8 not told apart yet (settings cj.top / cj.bottom): if exactly two sensors are not
        // assigned as probes, they are U7 and U8; use their mean for the whole row.
        if (g_cfg.cj_top_rom == 0 && g_cfg.cj_bottom_rom == 0 && nboard == 2 && nsum == 2)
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
