// Wi-Fi + small web interface. Either its own access point (SSID "hat-XXXX" from the
// MAC, WPA2, password generated on first boot) at http://192.168.4.1/, or a client of the
// home network (settings wifi.mode / wifi.home / wifi.home_pass). Both announce
// http://<wifi.hostname>.local/ by mDNS. Wi-Fi settings live in NVS "wifi", apply after reboot.
//   /                            page (main/web/index.html, embedded)
//   /font.woff2                  the page's typeface (main/web/font.woff2, embedded)
//   GET  /api/status             JSON snapshot
//   POST /api/all?set=C | ?mode=auto|off
//   POST /api/ch?n=N&set=C | &mode=auto|manual|off (manual duty: /api/set chN.manual)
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
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "nvs.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
// The page's typeface (Ubuntu Sans, variable, subset to Latin: main/web/font.woff2).
extern const char font_start[] asm("_binary_font_woff2_start");
extern const char font_end[] asm("_binary_font_woff2_end");

namespace app {

static const char* TAG = "web";
static char s_ssid[33];     // the access point's name
static WifiCfg s_cfg;       // as stored; changes apply after a reboot
static WifiCfg s_run;       // what this boot runs with (never written after start)
static bool s_client = false;  // the mode this boot actually runs in
static bool s_got_ip = false;  // client mode: has an address from the home network
static int s_clients = 0;
static char s_addr[24] = "";   // IP address, or why there is none (shown under Network)
static esp_timer_handle_t s_retry = nullptr;

// ------------------------------------------------------------------ Wi-Fi settings (NVS "wifi")
static void get_str(nvs_handle_t h, const char* key, char* buf, size_t n) {
    size_t len = n;
    if (nvs_get_str(h, key, buf, &len) != ESP_OK) buf[0] = 0;
}

static void load_wifi_settings() {
    WifiCfg c;  // read into a local: the UI task already runs and copies s_cfg under the lock
    std::snprintf(c.host, sizeof c.host, "hat");
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
        get_str(h, "pass", c.pass, sizeof c.pass);
        uint8_t v = 1;
        if (nvs_get_u8(h, "on", &v) == ESP_OK) c.on = v;
        v = 0;
        if (nvs_get_u8(h, "client", &v) == ESP_OK) c.client = v;
        get_str(h, "home", c.home, sizeof c.home);
        get_str(h, "hpass", c.home_pass, sizeof c.home_pass);
        char host[sizeof c.host];
        get_str(h, "host", host, sizeof host);
        if (host[0]) std::snprintf(c.host, sizeof c.host, "%s", host);
        if (std::strlen(c.pass) < 8) {
            // First boot: random WPA2 password, 10 characters without look-alikes.
            static const char cs[] = "abcdefghjkmnpqrstuvwxyz23456789";
            for (int i = 0; i < 10; ++i) c.pass[i] = cs[esp_random() % (sizeof(cs) - 1)];
            c.pass[10] = 0;
            nvs_set_str(h, "pass", c.pass);
            nvs_commit(h);
        }
        nvs_close(h);
    }
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char ssid[sizeof s_ssid];
    std::snprintf(ssid, sizeof ssid, "hat-%02X%02X", mac[4], mac[5]);
    Guard g;
    s_cfg = c;
    std::memcpy(s_ssid, ssid, sizeof s_ssid);
}

const char* wifi_ssid() { return s_ssid; }
int wifi_clients() { return s_clients; }
const char* wifi_address() { return s_addr; }
bool wifi_linked() { return s_client ? s_got_ip : s_clients > 0; }

void wifi_settings(WifiCfg* out) {
    Guard g;
    *out = s_cfg;
}

void wifi_store(const WifiCfg& c) {
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "on", c.on ? 1 : 0);
    nvs_set_u8(h, "client", c.client ? 1 : 0);
    nvs_set_str(h, "pass", c.pass);
    nvs_set_str(h, "home", c.home);
    nvs_set_str(h, "hpass", c.home_pass);
    nvs_set_str(h, "host", c.host);
    nvs_commit(h);
    nvs_close(h);
    Guard g;  // other tasks copy it under the lock (settings_access)
    s_cfg = c;  // takes effect after reboot
}

static void set_addr(const char* fmt, ...) {
    char b[sizeof s_addr];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    Guard g;
    std::memcpy(s_addr, b, sizeof s_addr);
}

static void on_wifi_event(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const auto* ev = static_cast<ip_event_got_ip_t*>(data);
        set_addr(IPSTR, IP2STR(&ev->ip_info.ip));
        s_got_ip = true;
        ESP_LOGI(TAG, "joined \"%s\": http://%s.local/ or http://%s/", s_run.home, s_run.host, s_addr);
        return;
    }
    if (base != WIFI_EVENT) return;
    switch (id) {
        case WIFI_EVENT_AP_STACONNECTED: ++s_clients; break;
        case WIFI_EVENT_AP_STADISCONNECTED: if (s_clients > 0) --s_clients; break;
        case WIFI_EVENT_STA_START: esp_wifi_connect(); break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            const auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
            s_got_ip = false;
            // Panel line: at most 17 characters after "IP".
            switch (ev->reason) {
                case WIFI_REASON_AUTH_FAIL:
                case WIFI_REASON_AUTH_EXPIRE:
                case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
                case WIFI_REASON_HANDSHAKE_TIMEOUT:
                    set_addr("wrong password");
                    break;
                case WIFI_REASON_NO_AP_FOUND:
                    set_addr("network not found");
                    break;
                case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
                case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
                    set_addr("security mismatch");  // e.g. a password set for an open network
                    break;
                default:
                    set_addr("error %d", ev->reason);
                    break;
            }
            ESP_LOGW(TAG, "\"%s\": %s (reason %d), retrying in 5 s", s_run.home, s_addr, ev->reason);
            esp_timer_start_once(s_retry, 5 * 1000 * 1000);  // keep trying: no fallback to AP
            break;
        }
        default: break;
    }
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
    void str(const char* s) {  // a JSON string, escaped
        add("\"");
        for (; *s; ++s) {
            const unsigned char c = static_cast<unsigned char>(*s);
            if (c == '"' || c == '\\') add("\\%c", c);
            else if (c < 0x20) add("\\u%04x", c);
            else add("%c", c);
        }
        add("\"");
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
    Alarm al[core::AlarmList::kCap];
    const int nal = alarm_list(al, core::AlarmList::kCap);
    char addr[24];
    {
        Guard g;
        std::snprintf(addr, sizeof addr, "%s", wifi_address());
    }
    {
        Guard g;
        o.add("{");
        o.num("power_w", g_live.power_w);
        o.num("amps", g_live.amps, 2);
        o.num("bus_v", g_live.bus_v, 2);
        o.num("budget_w", g_cfg.power.budget_w(), 0);
        o.add("\"stop\":%s,\"service\":%s,\"alarms\":%d,\"ina_ok\":%s,\"tc_ok\":%s,",
              g_live.stop ? "true" : "false", g_live.service ? "true" : "false",
              nal, g_live.ina_ok ? "true" : "false", g_live.tc_ok ? "true" : "false");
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
            // "Out" as on the panel's heater screen: the set duty in MAN, else the measured one.
            o.add("\"duty\":%d,\"manual\":%d,",
                  c.mode == Mode::Manual ? cc.manual_pct : static_cast<int>(c.duty_avg * 100 + 0.5f),
                  cc.manual_pct);
            o.num("cj", c.cj_c, 2);
            o.add("\"cj_src\":\"%s\",", c.cj_src == core::CjSource::Probe   ? "probe"
                                          : c.cj_src == core::CjSource::Board ? "board"
                                                                              : "internal");
            o.add("\"mode\":\"%s\",\"relay\":%s,\"queue\":%d,\"alarm\":%s,\"fault\":",
                  mode_str(c.mode), c.relay_on ? "true" : "false", c.queue_pos,
                  channel_alarm(n) ? "true" : "false");
            if (f)
                o.add("\"%s\"}", f);
            else
                o.add("null}");
            if (n < kN - 1) o.add(",");
        }
        // Diagnostics: every DS18B20 (role: U7, U8, or the channels using it as a probe),
        // the chips, the network address.
        o.add("],\"ow\":[");
        for (int i = 0; i < g_live.ow_count; ++i) {
            const OwSensor& s = g_live.ow[i];
            char id[12], role[24] = "";
            core::sensor_id(s.rom, id, sizeof id);
            if (s.rom == g_cfg.cj_top_rom) std::snprintf(role, sizeof role, "U7");
            else if (s.rom == g_cfg.cj_bottom_rom) std::snprintf(role, sizeof role, "U8");
            for (int n = 0; n < kN; ++n)
                if (g_cfg.ch[n].cj_ref == s.rom) {
                    const size_t l = std::strlen(role);
                    std::snprintf(role + l, sizeof role - l, "%sTC%d", l ? " " : "", n);
                }
            o.add("%s{\"id\":\"%s\",\"rom\":\"%016llx\",", i ? "," : "", id,
                  static_cast<unsigned long long>(s.rom));
            o.num("c", s.ok ? s.c : NAN, 2);
            o.add("\"fails\":%u,\"role\":\"%s\"}", static_cast<unsigned>(s.fails), role);
        }
        o.add("],\"chips\":{\"ina226\":%s,\"max31856\":%s,\"pcf8574\":%s,\"display\":%s},\"addr\":",
              g_live.ina_ok ? "true" : "false", g_live.tc_ok ? "true" : "false",
              g_live.pcf_ok ? "true" : "false", g_live.display_ok ? "true" : "false");
        o.str(addr);
        o.add(",\"alarm_list\":[");  // newest first; the panel shows the oldest as a popup
        for (int i = 0; i < nal; ++i) {
            o.add("%s{\"id\":%u,\"title\":", i ? "," : "", static_cast<unsigned>(al[i].id));
            o.str(al[i].title);
            o.add(",\"line1\":");
            o.str(al[i].line1);
            o.add(",\"line2\":");
            o.str(al[i].line2);
            o.add("}");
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
        const Mode m = !std::strcmp(v, "auto")     ? Mode::Auto
                       : !std::strcmp(v, "manual") ? Mode::Manual
                                                   : Mode::Off;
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
    char q[32], id[12];
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK &&
        httpd_query_key_value(q, "id", id, sizeof id) == ESP_OK)
        return reply(r, ack_alarm(static_cast<uint32_t>(std::strtoul(id, nullptr, 10))));
    ack_all_alarms();
    return reply(r, true);
}

static esp_err_t h_font(httpd_req_t* r) {
    httpd_resp_set_type(r, "font/woff2");
    httpd_resp_set_hdr(r, "Cache-Control", "max-age=604800");  // changes only with the firmware
    return httpd_resp_send(r, font_start, font_end - font_start);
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
        {"/api/action", HTTP_POST, h_action},    {"/font.woff2", HTTP_GET, h_font},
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
static void start_mdns(const char* host) {
    if (mdns_init() != ESP_OK) {
        ESP_LOGE(TAG, "mDNS failed");
        return;
    }
    mdns_hostname_set(host);
    mdns_instance_name_set("Heater controller");
    mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
}

void start_web() {
    load_wifi_settings();
    s_run = s_cfg;
    const WifiCfg& c = s_run;
    if (!c.on) {
        set_addr("Wi-Fi off");
        ESP_LOGI(TAG, "Wi-Fi off (menu Network, or console: set wifi.on on)");
        return;
    }
    esp_netif_init();
    esp_event_loop_create_default();
    s_client = c.client;
    esp_netif_t* nif = s_client ? esp_netif_create_default_wifi_sta() : esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(nif, c.host);  // the name the router lists
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&ic) != ESP_OK) {
        set_addr("Wi-Fi failed");
        ESP_LOGE(TAG, "Wi-Fi init failed");
        return;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, nullptr);
    wifi_config_t wc = {};
    if (s_client) {
        if (!c.home[0]) {
            set_addr("no network set");
            ESP_LOGW(TAG, "client mode, but no home network set (menu Network, or: set wifi.home ...)");
            return;
        }
        const esp_timer_create_args_t ta = {
            .callback = [](void*) { esp_wifi_connect(); }, .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK, .name = "wifi_retry", .skip_unhandled_events = true};
        esp_timer_create(&ta, &s_retry);
        std::memcpy(wc.sta.ssid, c.home, std::strlen(c.home));
        std::memcpy(wc.sta.password, c.home_pass, std::strlen(c.home_pass));
        wc.sta.threshold.authmode = c.home_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;  // WPA3 networks of either kind
        set_addr("connecting");
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &wc);
    } else {
        std::memcpy(wc.ap.ssid, s_ssid, std::strlen(s_ssid));
        wc.ap.ssid_len = static_cast<uint8_t>(std::strlen(s_ssid));
        std::memcpy(wc.ap.password, c.pass, std::strlen(c.pass));
        wc.ap.channel = 6;
        wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
        wc.ap.max_connection = 4;
        esp_wifi_set_mode(WIFI_MODE_AP);
        esp_wifi_set_config(WIFI_IF_AP, &wc);
        set_addr("192.168.4.1");
    }
    if (esp_wifi_start() != ESP_OK) {
        set_addr("Wi-Fi failed");
        ESP_LOGE(TAG, "Wi-Fi start failed");
        return;
    }
    if (s_client) esp_wifi_set_ps(WIFI_PS_NONE);  // mains powered: no modem sleep, quicker replies
    start_mdns(c.host);
    start_http();
    if (s_client)
        ESP_LOGI(TAG, "Wi-Fi client of \"%s\", name %s.local", c.home, c.host);
    else
        ESP_LOGI(TAG, "Wi-Fi AP \"%s\" password \"%s\" -> http://192.168.4.1/ or http://%s.local/",
                 s_ssid, c.pass, c.host);
}

}  // namespace app
