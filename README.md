# Family Clock · [MRPS](https://mrps.in)

**An IoT evolution of [`maniratansingh/wificlock`](https://github.com/maniratansingh/wificlock): the original ESP8266 MAX7219 LED matrix clock, ported to the ESP32-C3 Mini with cloud-synced firmware and a free-only Cloudflare family web app — built by [Mani Ratan Singh (MRPS)](https://mrps.in).**

Branding follows MRPS: teal accent (`#13b08a` / `#0e8c6d`) layered on May UI, an LED-dot mark with an MRPS teal centre pixel, and credits to [mrps.in](https://mrps.in) in the app header and footer.

- **Clock**: 4× MAX7219 8×8 modules (32×8), custom 3×5 digits, blinking colon, slide-up seconds, day/night brightness.
- **Cloud sync**: ESP32-C3 syncs with a Cloudflare Worker every 5 s (telemetry, commands, ACKs, versioned settings and calendar).
- **OTA updates**: firmware is built into static assets + manifest (no R2); the clock downloads to the inactive 1.9 MB slot, verifies SHA-256, flashes and restarts, all triggered from Settings → Firmware update.
- **Family app**: **Family Clock** PWA built with [May UI](https://github.com/adit-firdaus/may-ui) — preview-and-confirm messaging, quick statuses, birthdays, Uttar Pradesh 2027 holidays (public, executive and bank), activity feed, settings modal and live 32×8 LED preview.
- **Local fallbacks**: NTP, Open-Meteo weather, clock face, fallback birthdays and cached settings/calendar keep working without the cloud.
- **Zero billing**: Cloudflare Workers Free + Static Assets + D1 Free only. No R2, no paid features, no card required.

## Repository layout

| Path | Description |
|------|-------------|
| `wificlock_c3/wificlock_c3.ino` | **ESP32-C3 Mini cloud-sync firmware** (see [`wificlock_c3/README.md`](wificlock_c3/README.md)) |
| `wificlock_c3/cloud_secrets.example.h` | Template for `cloud_secrets.h` (Worker URL + device token; real file gitignored) |
| `cloud/` | **Cloudflare Worker + D1 + May UI PWA** (see [`cloud/README.md`](cloud/README.md)) |
| `tests/max7219_test/` | Standalone MAX7219 bring-up sketch (all-on, per-module, frame, checkerboard, moving bar) |
| `TESTING.md` | v1.0.0-beta verification log (hardware, cloud app, device sync, reproduce steps, known limits) |
| `wificlock.ino` | Original ESP8266 sketch, kept unchanged for reference |

## Architecture

```text
Family phone / browser
        │ HTTPS (same origin; put behind Cloudflare Access when private)
        ▼
Cloudflare Worker + Static Assets (singh-family-clock)
  ├── /                Family Clock PWA (May UI)
  ├── /api/family/*    state, messages, config (no in-app login)
  ├── /api/device/sync device telemetry, commands, ACKs, config + calendar
  └── D1               family, device, config, activity, birthdays, 52 holidays
        ▲
        │ outbound HTTPS POST every ~5 s (Bearer DEVICE_TOKEN)
        │
ESP32-C3 Mini firmware
  ├── cloud task (HTTPS)   → FreeRTOS queue → main loop
  ├── display engine       → MAX7219 (hardware FSPI 8 MHz, bit-bang fallback)
  ├── clock / weather      → NTP IST + Open-Meteo (local fallback)
  └── scheduler            → cloud/manual > birthday > holiday > weather > status
```

## ESP32-C3 Mini wiring

| ESP32-C3 Mini | MAX7219 module | Notes |
|---------------|----------------|-------|
| `5V` | `VCC` | 5 V recommended; normally the USB VBUS pin |
| `GND` | `GND` | Common ground is mandatory |
| `GPIO6` | `DIN` | SPI MOSI |
| `GPIO4` | `CLK` | SPI SCK |
| `GPIO5` | `CS` / `LOAD` | Chip select |

Pins avoid strapping pins (GPIO2/8/9), USB (GPIO18/19), UART0 (GPIO20/21) and onboard LEDs (GPIO8 Super Mini, GPIO7 LOLIN C3 Mini). Power notes: 5 V for the MAX7219 chain, short/thick power wires, bulk capacitance (470 µF + 0.1 µF) at the first module if you see flicker, and a 74AHCT125 level shifter is the reliable long-term logic interface.

## Family Clock web app (`cloud/`)

- Opens straight to **Family Clock** — no in-app login; gate the deployment with Cloudflare Access when privacy is needed.
- **Preview → confirm before sending**: compose text, quick statuses, birthday Wish and holiday Show all open a review dialog with a scrolling LED preview; nothing is sent until **Confirm & send**.
- **Birthdays**: Papa 24 Apr, Mummy 14 May, Khushboo Didi 25 May, Swati 14 Jun, Manshu 12 Nov — next-up highlight and one-tap Wish.
- **Holidays 2027 (Uttar Pradesh)**: 52 entries (27 public/gazetted, 2 executive-order, 23 bank-only) from the UP notification dated 17 Nov 2026; filterable list with Show buttons.
- **Settings modal**: day/night brightness and clock/text flip; versioned and pushed on next sync.
- **Activity & health**: sender, duration, priority, Queued → Sending → Displayed state; Online/Offline, RSSI, last sync, firmware.

## Firmware quick start

1. Install Arduino ESP32 core **3.3.12**, **MD_MAX72XX 3.5.1**, **ArduinoJson 7.4.3**.
2. Copy `wificlock_c3/cloud_secrets.example.h` → `wificlock_c3/cloud_secrets.h` (gitignored) and fill in `WIFI_SSID`, `WIFI_PASS` (2.4 GHz), `CLOUD_SYNC_URL` and `CLOUD_DEVICE_TOKEN`.
3. Compile and upload once over USB with the OTA partition scheme (`ESP32C3 Dev Module`, **USB CDC On Boot: Enabled**, **Partition Scheme: Minimal SPIFFS (1.9MB APP with OTA)**):

```bash
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" wificlock_c3
arduino-cli upload  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" -p /dev/cu.usbmodemXXXX wificlock_c3
```

After this first USB flash, future releases go over the air: bump `FIRMWARE_VERSION`, run `cd cloud && FIRMWARE_NOTES="…" npm run firmware:release`, then click **Settings → Firmware update → Update clock**.

Cloud firmware build `2.2.3-cloud` (core 3.3.12, MD_MAX72XX 3.5.1, ArduinoJson 7.4.3): **1,162,861 bytes flash (59% of the 1.9 MB OTA slot)**, **44,648 bytes global RAM (13%)**. Seconds digits are drawn directly (no slide-up transition since 2.2.2); 2.2.3 adds the MRPS boot banner and a rotated device token. Generated `.bin` files are gitignored because they embed the device token — build them locally with `npm run firmware:build`.

What the clock syncs:

- **Every ~5 s**: sends `fw`, `rssi`, `heap`, `uptime`, `state`, `currentText`, `configVersion`, `calendarVersion` and pending `acks`; receives commands (up to 3, priority ordered), config when version is behind, calendar on first sync/version bump, and a pending `ota` only after the family requested it.
- **Commands** go into the priority-aware manual queue; the clock ACKs `displayed` when a message starts (or `failed` if the queue is full/invalid).
- **Config** applies brightness (0–15) and orientation flips live.
- **Calendar** caches 5 birthdays + 52 holidays (`calendarVersion`), replacing the old hard-coded 2026 list.
- **OTA**: the Worker serves `/firmware/manifest.json` + a versioned `.bin` from static assets. The clock downloads to the inactive slot, verifies length + SHA-256, flashes, shows `UPDATING`, restarts and reports failures once so the UI can offer Retry.
- **Legacy logic kept**: manual/cloud queue → birthday (`HAPPY BIRTHDAY <NAME>`, 12 s, every 60 s) → holiday (`TODAY <TITLE>`, 10 s, every 30 s, skipped on birthdays) → morning weather (06:00–12:00, skipped on birthdays) → status (`UPDATING`, `NO WIFI`, `SYNCING TIME`) → clock face. Holidays also match the year (2027), so stale lists cannot fire later.

Details: [`wificlock_c3/README.md`](wificlock_c3/README.md) and [`cloud/README.md`](cloud/README.md).

## Deploy the cloud app

```bash
cd cloud
npm install
npm run build
npm run db:migrate:remote
npx wrangler deploy
```

Secrets: `npx wrangler secret put DEVICE_TOKEN` (only secret needed). `FAMILY_NAME` (`Family Clock`) is a plain var in `wrangler.jsonc`.

## Original ESP8266 version (unchanged)

`wificlock.ino` is the original NodeMCU / Wemos D1 Mini sketch: ESP8266 + MAX7219 (`DIN D7/GPIO13`, `CLK D5/GPIO14`, `CS D2/GPIO4`), NTP IST clock, Open-Meteo weather, birthdays/holidays, scrolling queue and an embedded web dashboard. It remains untouched for reference.
