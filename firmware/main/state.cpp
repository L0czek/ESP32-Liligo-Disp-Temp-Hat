// Shared state, settings (NVS), alarm queue and the commands used by UI and console.
#include <cstdio>
#include <cstring>

#include "app.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace app {

static const char* TAG = "state";
constexpr uint32_t kSettingsVersion = 3;  // 3: ChannelCfg::cj_ref

Settings g_cfg;
Live g_live;
hw::I2cBus g_i2c;
hw::Pcf8574 g_pcf;
hw::Max31856 g_max;
hw::Ina226 g_ina;
hw::Sh1106 g_oled;
hw::Encoder g_enc;

static SemaphoreHandle_t s_lock = nullptr;

void lock() {
    if (!s_lock) s_lock = xSemaphoreCreateRecursiveMutex();  // first call: app_main, single task
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}
void unlock() { xSemaphoreGiveRecursive(s_lock); }

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

// ------------------------------------------------------------------ settings
void settings_load() {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        e = nvs_flash_init();
    }
    Settings s;
    nvs_handle_t h;
    if (e == ESP_OK && nvs_open("hat", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s);
        if (nvs_get_blob(h, "cfg", &s, &len) == ESP_OK && len == sizeof(s) &&
            s.version == kSettingsVersion) {
            Guard g;
            g_cfg = s;
            ESP_LOGI(TAG, "settings loaded");
        } else {
            ESP_LOGW(TAG, "no valid settings, using defaults");
        }
        nvs_close(h);
    }
    Guard g;
    g_cfg.version = kSettingsVersion;
}

void settings_save() {
    Settings s;
    {
        Guard g;
        s = g_cfg;
        g_live.learned_dirty = false;
    }
    nvs_handle_t h;
    if (nvs_open("hat", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "cfg", &s, sizeof(s)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// ------------------------------------------------------------------ alarms
static constexpr int kAlarmQ = 8;
static Alarm s_alarms[kAlarmQ];
static int s_head = 0, s_count = 0;

void post_alarm(int channel, const char* title, const char* line1, const char* line2) {
    Alarm a = {};
    std::snprintf(a.title, sizeof a.title, "%s", title);
    std::snprintf(a.line1, sizeof a.line1, "%s", line1 ? line1 : "");
    std::snprintf(a.line2, sizeof a.line2, "%s", line2 ? line2 : "");
    a.channel = channel;
    ESP_LOGW("ALARM", "%s | %s | %s", a.title, a.line1, a.line2);
    Guard g;
    s_alarms[(s_head + s_count) % kAlarmQ] = a;
    if (s_count < kAlarmQ)
        ++s_count;
    else
        s_head = (s_head + 1) % kAlarmQ;
    if (channel >= 0 && channel < kN) g_live.ch[channel].alarm_unacked = true;
    ++g_live.alarms_unacked;
}

bool next_alarm(Alarm* a) {
    Guard g;
    if (s_count == 0) return false;
    *a = s_alarms[s_head];
    s_head = (s_head + 1) % kAlarmQ;
    --s_count;
    return true;
}

void ack_alarm(int n) {
    Guard g;
    if (n >= 0 && n < kN && g_live.ch[n].alarm_unacked) g_live.ch[n].alarm_unacked = false;
    if (g_live.alarms_unacked > 0) --g_live.alarms_unacked;
}

// ------------------------------------------------------------------ commands
void request_stop() {
    Guard g;
    if (!g_live.stop) ESP_LOGW(TAG, "STOP: all heaters off");
    g_live.stop = true;
    for (auto& c : g_live.ch) {
        c.want = false;
        c.service_on = false;
    }
}

void request_resume() {
    Guard g;
    if (g_live.stop) ESP_LOGW(TAG, "resume");
    g_live.stop = false;
}

void enter_service() {
    Guard g;
    g_live.service = true;
    for (auto& c : g_live.ch) {
        c.mode = Mode::Off;
        c.want = false;
        c.service_on = false;
    }
    ESP_LOGW(TAG, "service mode on");
}

void exit_service() {
    Guard g;
    for (auto& c : g_live.ch) {
        c.service_on = false;
        c.want = false;
    }
    g_live.service = false;
    ESP_LOGW(TAG, "service mode off");
}

bool service_toggle(int n) {
    if (n < 0 || n >= kN) return false;
    Guard g;
    ChannelLive& c = g_live.ch[n];
    if (!g_live.service) return false;
    if (c.service_on) {
        c.service_on = false;
        return true;
    }
    if (g_live.stop) return false;
    if (c.valid && c.temp_c > g_cfg.ch[n].max_c) return false;
    c.service_on = true;
    c.service_on_ms = now_ms();
    c.on_ref_c = NAN;
    return true;
}

void set_all_setpoint(float c) {
    {
        Guard g;
        for (auto& cc : g_cfg.ch) cc.setpoint_c = c < cc.max_c ? c : cc.max_c;
    }
    settings_save();
}

int set_all_mode(Mode m) {
    int n_ok = 0;
    for (int n = 0; n < kN; ++n) {
        bool en;
        {
            Guard g;
            en = g_cfg.ch[n].enabled;
        }
        if ((en || m == Mode::Off) && set_mode(n, m)) ++n_ok;
    }
    return n_ok;
}

bool set_mode(int n, Mode m) {
    if (n < 0 || n >= kN) return false;
    Guard g;
    if (m != Mode::Off && (!g_cfg.ch[n].enabled || g_live.stop || g_live.service)) return false;
    ChannelLive& c = g_live.ch[n];
    c.mode = m;
    c.on_ref_c = NAN;
    if (m == Mode::Off) c.want = false;
    return true;
}

}  // namespace app
