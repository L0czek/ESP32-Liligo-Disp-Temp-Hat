# Wi-Fi client mode and hat.local Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The board can join a home network (or stay an access point), announces itself as `<hostname>.local`, and shows its address in the Network settings.

**Architecture:** Four settings and one read-only line join the settings table (so panel, web and console get them for free); `web.cpp` keeps them in the `wifi` NVS namespace, starts Wi-Fi as AP or STA from them, and runs mDNS.

**Tech Stack:** ESP-IDF v6.1.1, `espressif/mdns` from the component registry, C++17, host tests.

**Spec:** `docs/superpowers/specs/2026-12-13-wifi-client-design.md`

## Global Constraints

- Mode, home network, home password, hostname apply after a reboot (`Result::reboot`).
- Hostname: `[A-Za-z0-9-]`, 1–32 characters, no leading/trailing `-`. Default `hat`.
- Home password: empty or 8–63 characters. Home network name: 0–32 characters (empty = none set).
- No automatic fallback to AP; no web login; no scan list.
- Settings blob untouched (Wi-Fi keys live in NVS namespace `wifi`).
- Commits: why in the body; unsigned (`-c commit.gpgsign=false`) as in this session.

## Review Focus

1. Client mode with an empty home network name: "not connected (no network set)", no crash, no silent AP. → on-board check, Task 2.
2. Home network or password containing spaces / `&` / `%` from the web page: stored exactly. → web path already decodes once (tested); `set_text` stores verbatim → test `wifi_client_texts` (Task 1).
3. Panel picker can enter a space (SSIDs may have one) but a hostname with a space is refused. → test `wifi_client_texts` (Task 1).

---

### Task 1: Table entries

**Files:** `components/core/include/setting_table.h`, `components/core/src/setting_table.cpp`, `components/gfx/src/menu.cpp` (space in the picker), tests `test/host/test_settings.cpp`, `test/host/test_menu.cpp` (Network line order).

**Interfaces (Produces):** `core::Env` gains `bool wifi_client; char home_ssid[33]; char home_pass[65]; char hostname[33]; const char* address;` (all in/out except `address`, shown only). Network group order: `wifi.on` Wi-Fi, `wifi.mode` Mode (choice `ap`, `client`), `wifi.home` Home network, `wifi.home_pass` Home passwd, `wifi.hostname` Hostname, `wifi.address` Address (info), `wifi.ssid` AP name (info), `wifi.pass` AP password, `wifi.clients` AP clients (info). All settable ones `reboot`, `wifi_changed`.

- [ ] Step 1: tests `wifi_client_texts`: mode `client` → `wifi_client`; `ap` back; home `My Net & Co` stored verbatim; home pass `""` ok, `short` refused, 8 chars ok; hostname `hat-2` ok, `-hat`, `hat-`, `my hat`, `""`, 33 chars refused; `format(wifi.address)` == env.address. Menu test: password editor path uses the AP password's new line index.
- [ ] Step 2: run, watch fail. Step 3: implement. Step 4: host suite passes. Step 5: commit.

### Task 2: Firmware: store, start as client, mDNS, address

**Files:** `main/idf_component.yml` (`espressif/mdns`), `main/CMakeLists.txt` (REQUIRES mdns), `main/web.cpp`, `main/app.h`, `main/settings_access.cpp`.

**Interfaces (Produces):** `bool wifi_client(); const char* wifi_home_ssid(); const char* wifi_home_pass(); const char* wifi_hostname(); void wifi_address(char* buf, size_t n);` and setters `wifi_set_client(bool)`, `wifi_set_home(const char* ssid, const char* pass)`, `wifi_set_hostname(const char*)` (NVS then RAM copy under Guard).

- [ ] Step 1: NVS keys `client`, `home`, `hpass`, `host`; load with defaults (AP, empty, empty, `hat`).
- [ ] Step 2: start: AP as today, or STA with the home network (`WIFI_AUTH_OPEN` threshold when the password is empty, else WPA2); `esp_netif_set_hostname`; reconnect on `WIFI_EVENT_STA_DISCONNECTED` (every 5 s) remembering the reason; `IP_EVENT_STA_GOT_IP` stores the IP. mDNS `mdns_init`, `mdns_hostname_set`, `_http._tcp` service on 80, in both modes.
- [ ] Step 3: `wifi_address`: AP → `hat.local 192.168.4.1`; client → `hat.local 10.0.0.7`, `connecting…`, `not connected (wrong password)` / `(network not found)` / `(no network set)`.
- [ ] Step 4: settings_access fills/persists the new Env fields; build; flash; console: `settings network`, set client with a bad network → `wifi.address` shows not connected after reboot; set `ap` back, reboot, AP works.
- [ ] Step 5: commit.

### Task 3: Docs

`firmware/UI.md` Network line, `firmware/README.md` Wi-Fi bullet, root `README.md` if it mentions 192.168.4.1 only. Commit.
