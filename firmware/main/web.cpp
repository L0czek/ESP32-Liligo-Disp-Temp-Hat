// Wi-Fi access point + small web interface.
//   SSID "hat-XXXX" (last MAC bytes), WPA2, password generated on first boot (NVS).
//   http://192.168.4.1/          page (main/web/index.html, embedded)
//   GET  /api/status             JSON snapshot
//   POST /api/all?set=C | ?mode=auto|off
//   POST /api/ch?n=N&set=C | &mode=auto|off
//   POST /api/stop, /api/resume, /api/ack
//   GET  /api/settings           every setting of the settings table, with value and range
//   POST /api/set                form body key=..&value=..  -> {"ok","msg","reboot"}
//   POST /api/action?name=reset_learned | name=calibrate&amps=A
// The web page goes through the same commands as the panel and console, so the power
// manager and all safety rules apply unchanged. Service mode stays panel-only.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "settings_access.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "nvs.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

namespace app {

static const char* TAG = "web";
static char s_ssid[33];
static char s_pass[65];
static bool s_on = true;
static int s_clients = 0;

// ------------------------------------------------------------------ Wi-Fi settings (NVS)
static void load_wifi_settings() {
    nvs_handle_t h;
    bool have = false;
    if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
        size_t len = sizeof(s_pass);
        have = nvs_get_str(h, "pass", s_pass, &len) == ESP_OK && std::strlen(s_pass) >= 8;
        uint8_t on = 1;
        if (nvs_get_u8(h, "on", &on) == ESP_OK) s_on = on;
        if (!have) {
            // First boot: random WPA2 password, 10 characters without look-alikes.
            static const char cs[] = "abcdefghjkmnpqrstuvwxyz23456789";
            for (int i = 0; i < 10; ++i) s_pass[i] = cs[esp_random() % (sizeof(cs) - 1)];
            s_pass[10] = 0;
            nvs_set_str(h, "pass", s_pass);
            nvs_commit(h);
        }
        nvs_close(h);
    }
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    std::snprintf(s_ssid, sizeof s_ssid, "hat-%02X%02X", mac[4], mac[5]);
}

const char* wifi_ssid() { return s_ssid; }
const char* wifi_pass() { return s_pass; }
bool wifi_on() { return s_on; }
int wifi_clients() { return s_clients; }

bool wifi_set_pass(const char* p) {
    const size_t n = std::strlen(p);
    if (n < 8 || n > 63) return false;
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_set_str(h, "pass", p);
    nvs_commit(h);
    nvs_close(h);
    Guard g;  // other tasks copy it under the lock (settings_access)
    std::snprintf(s_pass, sizeof s_pass, "%s", p);
    return true;  // takes effect after reboot
}

void wifi_set_on(bool on) {
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "on", on ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
    Guard g;
    s_on = on;  // takes effect after reboot
}

static void on_wifi_event(void*, esp_event_base_t, int32_t id, void*) {
    if (id == WIFI_EVENT_AP_STACONNECTED) ++s_clients;
    if (id == WIFI_EVENT_AP_STADISCONNECTED && s_clients > 0) --s_clients;
}

// ------------------------------------------------------------------ JSON helpers
struct Out {
    char* buf;
    size_t cap, len = 0;
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list ap;
        va_start(ap, fmt);
        const int n = std::vsnprintf(buf + len, cap - len, fmt, ap);
        va_end(ap);
        if (n > 0) len = std::min(cap - 1, len + static_cast<size_t>(n));
    }
    void num(const char* key, float v, int dec = 1) {
        if (std::isnan(v) || std::isinf(v))
            add("\"%s\":null,", key);
        else
            add("\"%s\":%.*f,", key, dec, v);
    }
};

static const char* mode_str(Mode m) {
    return m == Mode::Auto ? "auto" : m == Mode::Manual ? "manual" : "off";
}

static esp_err_t h_status(httpd_req_t* r) {
    static char buf[4096];
    Out o{buf, sizeof buf};
    {
        Guard g;
        o.add("{");
        o.num("power_w", g_live.power_w);
        o.num("amps", g_live.amps, 2);
        o.num("bus_v", g_live.bus_v, 2);
        o.num("budget_w", g_cfg.power.budget_w(), 0);
        o.add("\"stop\":%s,\"service\":%s,\"alarms\":%d,\"ina_ok\":%s,\"tc_ok\":%s,",
              g_live.stop ? "true" : "false", g_live.service ? "true" : "false",
              g_live.alarms_unacked, g_live.ina_ok ? "true" : "false", g_live.tc_ok ? "true" : "false");
        o.num("cj_top", g_live.cj_top, 2);
        o.num("cj_bottom", g_live.cj_bottom, 2);
        o.add("\"uptime_s\":%u,\"ch\":[", static_cast<unsigned>(now_ms() / 1000));
        for (int n = 0; n < kN; ++n) {
            const ChannelLive& c = g_live.ch[n];
            const ChannelCfg& cc = g_cfg.ch[n];
            const char* f = channel_fault(c);
            o.add("{\"n\":%d,\"enabled\":%s,", n, cc.enabled ? "true" : "false");
            o.num("temp", c.valid ? c.temp_c : NAN);
            o.num("set", cc.setpoint_c, 0);
            o.num("max", cc.max_c, 0);
            o.num("power_w", c.power_w, 0);
            o.num("cj", c.cj_c, 2);
            o.add("\"cj_src\":\"%s\",", c.cj_src == core::CjSource::Probe   ? "probe"
                                          : c.cj_src == core::CjSource::Board ? "board"
                                                                              : "internal");
            o.add("\"mode\":\"%s\",\"relay\":%s,\"queue\":%d,\"alarm\":%s,\"fault\":",
                  mode_str(c.mode), c.relay_on ? "true" : "false", c.queue_pos,
                  c.alarm_unacked ? "true" : "false");
            if (f)
                o.add("\"%s\"}", f);
            else
                o.add("null}");
            if (n < kN - 1) o.add(",");
        }
        o.add("]}");
    }
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, buf, static_cast<ssize_t>(o.len));
}

static esp_err_t reply(httpd_req_t* r, bool ok, const char* msg = nullptr, bool reboot = false) {
    httpd_resp_set_type(r, "application/json");
    if (!ok) httpd_resp_set_status(r, "409 Conflict");
    char b[128];  // messages are the firmware's own: no quotes to escape
    std::snprintf(b, sizeof b, "{\"ok\":%s,\"msg\":\"%s\",\"reboot\":%s}", ok ? "true" : "false",
                  msg ? msg : "", reboot ? "true" : "false");
    return httpd_resp_sendstr(r, b);
}

static bool q(httpd_req_t* r, const char* key, char* val, size_t n) {
    char qs[128];
    if (httpd_req_get_url_query_str(r, qs, sizeof qs) != ESP_OK) return false;
    return httpd_query_key_value(qs, key, val, n) == ESP_OK;
}

static esp_err_t h_all(httpd_req_t* r) {
    char v[16];
    if (q(r, "set", v, sizeof v)) {
        const float c = std::strtof(v, nullptr);
        if (!(c >= 0 && c <= 1500)) return reply(r, false, "bad setpoint");
        set_all_setpoint(c);
        return reply(r, true);
    }
    if (q(r, "mode", v, sizeof v)) {
        if (!std::strcmp(v, "off")) {
            set_all_mode(Mode::Off);
            return reply(r, true);
        }
        if (!std::strcmp(v, "auto")) {
            const int n = set_all_mode(Mode::Auto);
            return reply(r, n > 0, n > 0 ? nullptr : "no channel enabled, or STOP / service mode");
        }
    }
    return reply(r, false, "bad request");
}

static esp_err_t h_ch(httpd_req_t* r) {
    char v[16];
    if (!q(r, "n", v, sizeof v)) return reply(r, false, "missing n");
    const int n = std::atoi(v);
    if (n < 0 || n >= kN) return reply(r, false, "bad n");
    if (q(r, "set", v, sizeof v)) {
        char key[16];
        std::snprintf(key, sizeof key, "ch%d.setpoint", n);
        core::Ref ref;
        core::find(key, &ref);
        const core::Result res = change_setting([&](core::Env& e) { return core::set_text(ref, e, v); });
        return reply(r, res.ok, res.msg);
    }
    if (q(r, "mode", v, sizeof v)) {
        const Mode m = !std::strcmp(v, "auto") ? Mode::Auto : Mode::Off;
        const bool ok = set_mode(n, m);
        return reply(r, ok, ok ? nullptr : "channel not fitted, or STOP / service mode");
    }
    return reply(r, false, "bad request");
}

// ------------------------------------------------------------------ settings
// One JSON object per setting, each built under the lock and sent after it (chunked).
static esp_err_t h_settings(httpd_req_t* r) {
    static char buf[1024];  // the HTTP server runs one request at a time
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_send_chunk(r, "[", 1);
    bool first = true;
    for (int i = 0; i < core::ref_count(); ++i) {
        const core::Ref ref = core::ref_at(i);
        buf[0] = ',';
        int len = -1;
        read_settings([&](const core::Env& e) { len = core::to_json(ref, e, buf + 1, sizeof buf - 1); });
        if (len < 0) continue;  // too long: left out rather than sent broken
        if (httpd_resp_send_chunk(r, first ? buf + 1 : buf, first ? len : len + 1) != ESP_OK) return ESP_FAIL;
        first = false;
    }
    httpd_resp_send_chunk(r, "]", 1);
    return httpd_resp_send_chunk(r, nullptr, 0);
}

static esp_err_t h_set(httpd_req_t* r) {
    char body[257];
    if (r->content_len >= sizeof body) return reply(r, false, "too long");
    int got = 0;
    while (got < static_cast<int>(r->content_len)) {
        const int n = httpd_req_recv(r, body + got, r->content_len - got);
        if (n <= 0) return reply(r, false, "bad request");
        got += n;
    }
    body[got] = 0;
    char key[40], val[200];
    if (httpd_query_key_value(body, "key", key, sizeof key) != ESP_OK ||
        httpd_query_key_value(body, "value", val, sizeof val) != ESP_OK)
        return reply(r, false, "bad request");
    core::url_decode(key);
    core::url_decode(val);
    core::Ref ref;
    if (!core::find(key, &ref)) return reply(r, false, "no such setting");
    const core::Result res = change_setting([&](core::Env& e) { return core::set_text(ref, e, val); });
    return reply(r, res.ok, res.msg, res.reboot);
}

static esp_err_t h_action(httpd_req_t* r) {
    char v[24];
    if (!q(r, "name", v, sizeof v)) return reply(r, false, "bad request");
    if (!std::strcmp(v, "reset_learned")) {
        reset_learned();
        return reply(r, true, "learned powers cleared");
    }
    if (!std::strcmp(v, "calibrate") && q(r, "amps", v, sizeof v)) {
        char msg[48];
        const bool ok = calibrate_current(std::strtof(v, nullptr), msg, sizeof msg);
        return reply(r, ok, msg);
    }
    return reply(r, false, "bad request");
}

static esp_err_t h_stop(httpd_req_t* r) {
    request_stop();
    return reply(r, true);
}

static esp_err_t h_resume(httpd_req_t* r) {
    request_resume();
    return reply(r, true);
}

static esp_err_t h_ack(httpd_req_t* r) {
    for (int n = 0; n < kN; ++n) ack_alarm(n);
    Guard g;
    g_live.alarms_unacked = 0;
    return reply(r, true);
}

static esp_err_t h_index(httpd_req_t* r) {
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, index_html_start, index_html_end - index_html_start);
}

static void start_http() {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;
    cfg.core_id = 0;  // keep core 1 for the control tasks
    cfg.max_uri_handlers = 12;
    httpd_handle_t srv = nullptr;
    if (httpd_start(&srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server failed");
        return;
    }
    const struct {
        const char* uri;
        httpd_method_t m;
        esp_err_t (*h)(httpd_req_t*);
    } routes[] = {
        {"/", HTTP_GET, h_index},          {"/api/status", HTTP_GET, h_status},
        {"/api/all", HTTP_POST, h_all},    {"/api/ch", HTTP_POST, h_ch},
        {"/api/stop", HTTP_POST, h_stop},  {"/api/resume", HTTP_POST, h_resume},
        {"/api/ack", HTTP_POST, h_ack},
        {"/api/settings", HTTP_GET, h_settings}, {"/api/set", HTTP_POST, h_set},
        {"/api/action", HTTP_POST, h_action},
    };
    for (const auto& rt : routes) {
        httpd_uri_t u = {};
        u.uri = rt.uri;
        u.method = rt.m;
        u.handler = rt.h;
        httpd_register_uri_handler(srv, &u);
    }
}

// ------------------------------------------------------------------ start
void start_web() {
    load_wifi_settings();
    if (!s_on) {
        ESP_LOGI(TAG, "Wi-Fi off (menu Network, or console: set wifi.on on)");
        return;
    }
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&ic) != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed");
        return;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, nullptr);
    wifi_config_t wc = {};
    std::memcpy(wc.ap.ssid, s_ssid, std::strlen(s_ssid));
    wc.ap.ssid_len = static_cast<uint8_t>(std::strlen(s_ssid));
    std::memcpy(wc.ap.password, s_pass, std::strlen(s_pass));
    wc.ap.channel = 6;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wc.ap.max_connection = 4;
    esp_wifi_set_mode(WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (esp_wifi_start() != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start failed");
        return;
    }
    start_http();
    ESP_LOGI(TAG, "Wi-Fi AP \"%s\" password \"%s\" -> http://192.168.4.1/", s_ssid, s_pass);
}

}  // namespace app
