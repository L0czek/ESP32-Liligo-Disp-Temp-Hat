# Wi-Fi client mode and hat.local

Date: 2026-12-13. Status: approved in conversation (short design).

## Why

The board is only an access point (`hat-XXXX`, 192.168.4.1): using the web page means
switching the phone or PC to its network. The user wants it to join their own network
instead, see its address somewhere in the settings, reach it by name, and be able to
switch back to access-point mode from the panel.

## Goals

- Mode setting: access point (as today) or client of a home network.
- Home network name and password settings; configurable on the panel, the web page and
  the console, like every setting (one entry each in the settings table).
- Hostname setting (default `hat`): announced by mDNS as `<hostname>.local` and sent to the
  router as the DHCP hostname. Works in both modes.
- Address shown read-only in Network: `hat.local` and the IP, or "connecting…" /
  "not connected (<reason>)" in client mode.
- The way back is the panel: Mode → access point, reboot.

## Non-goals / decided

- No automatic fallback to the access point when the home network is unreachable: the
  board keeps retrying and the panel shows why. (User's call: the on-device switch is enough.)
- No login on the web page (user accepted): on the home network anyone on it reaches the
  heater controls, as anyone with the access-point password does today.
- No network scan list; the name is typed (character picker on the panel).
- Mode, home network, home password and hostname apply after a reboot, as the existing
  Wi-Fi settings do, and say so.

## Approaches

- **Table entries + mDNS component (chosen).** Four new settings in the existing table;
  mDNS from Espressif's component registry (`espressif/mdns`, one line in
  `idf_component.yml`, the same way onewire/ds18b20 come in; ESP-IDF 6 has no built-in
  mDNS). About ten lines to start it.
- **Without mDNS.** Only the IP shown on the panel. Rejected: the user wanted the name
  if it is not a hassle, and it is not.

## Details

- Hostname: letters, digits and `-`, 1–32 characters, not starting or ending with `-`.
- Home password: empty (open network) or 8–63 characters (WPA2).
- Client mode with no home network name set: behaves as "not connected (no network
  set)" — no silent switch to AP.
- Stored with the other Wi-Fi keys in the `wifi` NVS namespace (not the settings blob:
  no settings-version bump).
- Host tests: the new settings' rules (hostname characters and length, password length
  or empty, mode choice, reboot flag). The connection itself is checked on the board.
