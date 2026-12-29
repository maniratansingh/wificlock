# Family Clock · [MRPS](https://mrps.in)

**An IoT evolution of [`maniratansingh/wificlock`](https://github.com/maniratansingh/wificlock): the original ESP8266 MAX7219 LED matrix clock, ported to the ESP32-C3 Mini with cloud-synced firmware and a free-only Cloudflare family web app — built by [Mani Ratan Singh (MRPS)](https://mrps.in).**

Branding follows MRPS: teal accent (`#13b08a` / `#0e8c6d`) layered on May UI, an LED-dot mark with an MRPS teal centre pixel, and credits to [mrps.in](https://mrps.in) in the app header and footer.

> **New here? Start with the [Complete Setup & Configuration Guide → SETUP.md](SETUP.md)** — pinout/wiring diagram, cloud deployment, secrets, flashing, adding multiple clocks, management page and OTA releases.

- **Clock**: 4× MAX7219 8×8 modules (32×8), custom 3×5 digits, blinking colon, retro rolling seconds (clean single-source renderer restored in 2.3.0), automatic day/night brightness, and stutter-free message scrolling (pre-rendered frames + display loop priority above network tasks, 2.4.3).
- **BLE companion (2.5.8-cloud)**: ESP32-C3 advertises over BLE as `MRPS Family Clock` (with 128-bit ANCS service solicitation so it appears in iPhone Settings) and pairs with an iPhone. Apple Music Now Playing becomes a persistent one-page screen — a very short song code (up to 5 characters from the whole title compacted without spaces (e.g. Ik Junoon → IKJU, Naina → NAIN)) plus elapsed time counting up with clock-style rolling seconds; when the next song starts, the title rolls up vertically like the clock seconds flip. BLE notifications use compact one-page 8-character pages with a vertical roll in/out (no long ticker). SMS/iMessage/WhatsApp/mail/chat messages are intentionally ignored completely (no OTP parsing or message previews); only calls are shown (`CALL <name>`). Notifications are suppressed while music is playing. The clock, Wi-Fi and cloud keep working without the phone. Music control buttons, battery, buttons, replies and other unapproved features are not implemented. Built on NimBLE only; verified on a physical iPhone 17 Pro + ESP32-C3 (see `TESTING.md` §19).
- **Multi-clock mirroring**: flash the same firmware + secrets to any number of ESP32-C3 boards (tested with 2, ready for 23+). Each board registers its own MAC; every family message, setting, calendar, schedule and OTA update broadcasts to all clocks automatically. No per-device code changes needed.
- **Cloud sync**: every ESP32-C3 syncs with a Cloudflare Worker every 5 s (per-board telemetry, broadcast commands, ACKs, versioned settings, calendar and daily schedules).
- **OTA updates**: firmware is built into static assets + manifest (no R2); the clock downloads to the inactive 1.9 MB slot, verifies SHA-256, flashes and restarts with automatic bootloader rollback if a new image fails its 30 s WiFi health check. Rollouts are staged one clock at a time (canary must report healthy on the new version before the next board is offered it); triggered from Settings → Firmware update.
- **Family app**: **Family Clock** PWA built with [May UI](https://github.com/adit-firdaus/may-ui) — three clean cards: live 32×8 LED preview (with the retro rolling-seconds flip), preview-and-confirm messaging with repeat counts and icon-only sender identity, and a full-width activity feed. No display names or “Save name” step — pick an icon (bull, elephant, lion, tiger, panda, human, dog, rabbit) and send. Daily scheduled messages, automatic birthdays/holidays on the clock, an accessible Settings button and a hidden Advanced mode for firmware/OTA controls.
- **Local fallbacks**: NTP, Open-Meteo weather, clock face, fallback birthdays and cached settings/calendar keep working without the cloud.
- **Zero billing**: Cloudflare Workers Free + Static Assets + D1 Free only. No R2, no paid features, no card required.

## Repository layout

| Path | Description |
|------|-------------|
| [`SETUP.md`](SETUP.md) | **Complete setup & configuration guide** — wiring, cloud deploy, secrets, flashing, multi-clock, management page, OTA |
| [`docs/wiring-pinout.svg`](docs/wiring-pinout.svg) | Wiring & pinout diagram (ESP32-C3 Mini → 4× MAX7219) |
| `wificlock_c3/wificlock_c3.ino` | **ESP32-C3 Mini cloud-sync + BLE firmware 2.5.8-cloud** (see [`wificlock_c3/README.md`](wificlock_c3/README.md)) |
| `wificlock_c3/ble_companion.*`, `ancs_client.*`, `ams_client.*`, `notification_manager.*`, `display_priority_manager.*`, `ble_companion_config.h` | Modular NimBLE BLE companion (advertising/pairing/bonding, ANCS notifications, AMS Now Playing music info, priority overlay) |
| `wificlock_c3/cloud_secrets.example.h` | Template for `cloud_secrets.h` (Wi-Fi, Worker URL, device token; real file gitignored) |
| `cloud/` | **Cloudflare Worker + D1 + May UI PWA + `/manage`** (see [`cloud/README.md`](cloud/README.md)) |
| `tests/max7219_test/` | Standalone MAX7219 bring-up sketch (all-on, per-module, frame, checkerboard, moving bar) |
| `TESTING.md` | Full verification log (hardware, cloud app, device sync, multi-clock, OTA, reproduce steps, known limits) |
| `wificlock.ino` | Original ESP8266 sketch, kept unchanged for reference |

## Architecture

```text
Family phone / browser
        │ HTTPS (same origin; put behind Cloudflare Access when private)
        ▼
Cloudflare Worker + Static Assets (singh-family-clock)
  ├── /                    Family Clock PWA (May UI)
  ├── /manage              password-protected management page (clocks + OTA)
  ├── /api/family/*        state, messages, config, daily schedules (no in-app login)
  ├── /api/admin/*         management status + update-all (X-Admin-Password)
  ├── /api/device/sync     per-board telemetry (nodeId MAC), broadcast commands, ACKs, config, calendar, schedules, OTA
  └── D1                   family, device, config, activity, birthdays, 52 holidays, schedules,
                           clock_nodes (per-board), clock_deliveries (broadcast ACKs)
        ▲
        │ outbound HTTPS POST every ~5 s (Bearer DEVICE_TOKEN) from each board
        │
ESP32-C3 Mini firmware (same firmware on every clock; sends MAC nodeId)
  ├── cloud task (HTTPS)   → FreeRTOS queue → main loop
  ├── display engine       → MAX7219 (hardware FSPI 8 MHz, bit-bang fallback)
  ├── clock / weather      → NTP IST + Open-Meteo (local fallback)
  ├── daily messages       → on-device IST schedules (e.g. GOOD NIGHT at 22:00)
  ├── BLE companion (NimBLE) → advertises (ANCS solicitation); iPhone pairing + compact one-page notifications + AMS Now Playing screen
  └── scheduler            → cloud/manual > BLE notification overlay > Now Playing screen/clock > birthday > holiday > weather > status
```

## ESP32-C3 Mini wiring & pinout

![ESP32-C3 Mini to 4× MAX7219 wiring and pinout](docs/wiring-pinout.svg)

| ESP32-C3 Mini | MAX7219 module | Notes |
|---------------|----------------|-------|
| `5V` | `VCC` | 5 V recommended; normally the USB VBUS pin |
| `GND` | `GND` | Common ground is mandatory |
| `GPIO6` | `DIN` | SPI MOSI |
| `GPIO4` | `CLK` | SPI SCK |
| `GPIO5` | `CS` / `LOAD` | Chip select |

Daisy-chain the four modules: **OUT** (`5V`, `GND`, `DOUT`, `CLK`, `CS`) → next module **IN** (`VCC`, `GND`, `DIN`, `CLK`, `CS`). `HARDWARE_TYPE = MD_MAX72XX::FC16_HW`, `MAX_DEVICES = 4`. No extra hardware is needed for the BLE companion; GPIO9 is a strapping pin and stays free.

Pins avoid strapping pins (GPIO2/8/9), USB (GPIO18/19), UART0 (GPIO20/21) and onboard LEDs (GPIO8 Super Mini, GPIO7 LOLIN C3 Mini). Power notes: 5 V for the MAX7219 chain, short/thick power wires, bulk capacitance (470 µF + 0.1 µF) at the first module if you see flicker, and a 74AHCT125 level shifter is the reliable long-term logic interface. Full build guide, including iPhone pairing/permission steps: **[SETUP.md](SETUP.md)**.

## Family Clock web app (`cloud/`)

- Opens straight to **Family Clock** (MRPS branding) — no in-app login; gate the deployment with Cloudflare Access when privacy is needed.
- **Three consistent elements only:** (1) live 32×8 preview card with the same retro rolling-seconds flip animation as the physical clock (clock face, draft preview, replay), (2) Send a message card with **Preview & send → Confirm & send**, (3) full-width Family activity feed showing only the **latest 10 messages** — older history is deleted automatically to save space and keep the feed clean.
- **Light (default) & dark mode:** a single minimal sun/moon icon in the top-right corner toggles themes instantly with a small pop; light is the default even when the phone is in dark mode, and the choice is remembered. Light mode uses high-contrast slate text (tertiary labels 5.7:1), stronger status badges, crisp white cards with soft shadows and a pale blue-grey background — dark mode keeps the current deep-black look.
- **Sender chosen at confirmation:** the main page stays clean — no avatar strips or name controls. In the **Send this message?** dialog, **Send as** asks you to pick a bull, elephant, lion, tiger, panda, human, dog or rabbit, or type a name instead (optional). No “Family/Papa” clutter; activity shows the avatar icon, or the custom name if one was typed. Existing legacy text names in history map to icons automatically.
- **Repeat-count messages instead of seconds:** choose **1×, 2×, 3×, 4× or 6×**. Each repeat is one complete scroll pass (or a 2.5 s display for text that fits on screen), separated by a short 160 ms blank beat; messages are never cut off mid-letter. Long text simply takes as many seconds as its full passes need.
- **Daily messages:** schedule custom texts like `GOOD MORNING` / `GOOD NIGHT` at an IST time (Every day / Weekdays / Weekends) with its own repeat count, toggle or delete them; synced to the clock and evaluated on-device even if the cloud is offline.
- **Message history cap:** only the latest **10** finished messages are kept in D1 and shown in Family activity (active queued/delivered messages are never removed); older rows are pruned automatically on new sends/ACKs, with no “Show older” pile-up.
- **Clean by default, technical on demand:** birthdays/holidays stay automatic on the clock and their dashboard cards/quick-status buttons were removed. Wi-Fi/Sync/Firmware metrics, status badge, activity repeat count and the OTA **Firmware update** block are hidden behind **Settings → Advanced mode** (off by default). Messages always play in the exact order they are sent — no Play next button.
- **Settings:** a visible **Settings** button opens a viewport-fixed, safe-area-aware scrollable settings sheet (built with May UI) with automatic day/night brightness (06:00–20:00 day, 20:00–06:00 night) and clock/text flip switches.
- **Management page (`/manage`):** password-protected page (password stored as Worker secret `ADMIN_PASSWORD`, never in the repo). Shows live online/total clocks, each board’s MAC, firmware, last check-in, Wi-Fi RSSI, uptime and state, plus a one-click **Update all clocks** OTA action; session unlocks per tab with a Lock button, light/dark toggle and mobile layout.

## Firmware quick start

1. Install Arduino ESP32 core **3.3.12**, **MD_MAX72XX 3.5.1**, **ArduinoJson 7.4.3**.
2. Copy `wificlock_c3/cloud_secrets.example.h` → `wificlock_c3/cloud_secrets.h` (gitignored) and fill in `WIFI_SSID`, `WIFI_PASS` (2.4 GHz), `CLOUD_SYNC_URL` and `CLOUD_DEVICE_TOKEN`.
3. Compile and upload once over USB with the OTA partition scheme (`ESP32C3 Dev Module`, **USB CDC On Boot: Enabled**, **Partition Scheme: Minimal SPIFFS (1.9MB APP with OTA)**):

```bash
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" wificlock_c3
arduino-cli upload  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" -p /dev/cu.usbmodemXXXX wificlock_c3
```

After this first USB flash, future releases go over the air: bump `FIRMWARE_VERSION`, run `cd cloud && FIRMWARE_NOTES="…" npm run firmware:release`, then click **Settings → Firmware update → Update clock**. For the BLE build, test over USB first using the checklist in `SETUP.md` §6 and `TESTING.md` §19 before publishing it OTA.

Cloud firmware build `2.5.8-cloud` (core 3.3.12, MD_MAX72XX 3.5.1, ArduinoJson 7.4.3, NimBLE): **1,439,871 bytes flash (73% of the 1.9 MB OTA slot)**, **58,480 bytes global RAM (17%)**. **2.5.8** is the current BLE build: advertise/pair/bond persistence, ANCS notification sharing (iPhone notification-sharing allow) with compact one-page 8-character vertical-roll pages, and standard AMS Now Playing as a persistent screen showing a short song code + elapsed time ticking with clock-style rolling digits (title rolls up on song change). all notifications except calls are ignored (messages, other apps, and OTP parsing removed); notifications are suppressed while music plays. Earlier 2.5.x fixes include NimBLE BLE-memory boot fix, iPhone Settings ANCS solicitation visibility, automatic bootloader rollback on failed OTA health check, and staged one-clock-at-a-time OTA. Media control buttons, battery, BOOT buttons, replies and other unapproved features are not included. **2.4.0** replaced message seconds with **repeat counts** (`repeatCount` 1–6): each repeat is one complete scroll pass (or 2.5 s hold for text that fits), with a fixed 160 ms blank beat between repeats and before the clock/next message. **2.4.3** made scrolling stutter-free (pre-rendered column buffer, display loop priority above TLS tasks, non-blocking USB serial, background weather fetch). **2.4.4** added cloud-side message-history retention (latest 10 kept in D1/UI). **2.4.5** added the light (default) / dark theme switcher. **2.4.6** adds multi-clock mirroring: each board sends its MAC (`nodeId`); the Worker tracks every board separately and broadcasts each message/ACK/OTA to all clocks (OTA 2.4.5 → 2.4.6 installed on both boards and verified online, 2/2). Legacy `durationSec` remains accepted (mapped 15s→1×, 30s→2×, 45s→3×, 60s→4×). Keeps **2.3.0** retro rolling seconds (`drawSecondsRoll`), **2.3.1** clean pass-completion exit, **2.3.2** OTA download retry, and the MRPS boot banner/rotated token. Generated `.bin` files are gitignored because they embed the device token — build them locally with `npm run firmware:build`. Physical iPhone BLE behavior was verified on 30 Dec 2026 (see `TESTING.md` §19); the second clock still needs USB recovery from the old 2.5.0 boot loop.

What the clock syncs:

- **Every ~5 s**: sends `fw`, `nodeId` (board MAC), `rssi`, `heap`, `uptime`, `state`, `currentText`, `configVersion`, `calendarVersion`, `scheduleVersion` and pending `acks`; receives its own broadcast commands (up to 3, oldest first / FIFO), config when version is behind, calendar on first sync/version bump, schedules when behind, and a pending `ota` after an update is requested.
- **Commands** go into the manual queue and play strictly first-in, first-out; the clock ACKs `displayed` when a message starts (or `failed` if the queue is full/invalid).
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

Secrets: `npx wrangler secret put DEVICE_TOKEN` and `npx wrangler secret put ADMIN_PASSWORD` (management page password; never committed). `FAMILY_NAME` (`Family Clock`) is a plain var in `wrangler.jsonc`. See **[SETUP.md](SETUP.md)** for the full step-by-step configuration, multi-clock flashing and management page guide.

## Original ESP8266 version (unchanged)

`wificlock.ino` is the original NodeMCU / Wemos D1 Mini sketch: ESP8266 + MAX7219 (`DIN D7/GPIO13`, `CLK D5/GPIO14`, `CS D2/GPIO4`), NTP IST clock, Open-Meteo weather, birthdays/holidays, scrolling queue and an embedded web dashboard. It remains untouched for reference.
