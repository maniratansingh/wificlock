# ESP32-C3 Mini Family Clock firmware (cloud sync) · MRPS

Part of **Family Clock by [MRPS — Mani Ratan Singh](https://mrps.in)**.

`wificlock_c3.ino` is the ESP32-C3 Mini + 4× MAX7219 (32×8) firmware, currently **`2.5.0-cloud`**. It keeps the original clock, NTP, weather, scrolling, birthday/holiday and priority logic, adds a small Cloudflare sync client, and adds a **BLE companion** (NimBLE) for iPhone notifications (ANCS), media metadata/controls (AMS) and low-battery warnings. The local web server/HTML dashboard has been removed — the family UI and `/manage` page live in `cloud/`.

Full build, wiring, flashing and multi-clock setup guide: **[SETUP.md](../SETUP.md)**. Wiring diagram: **[docs/wiring-pinout.svg](../docs/wiring-pinout.svg)**.

![ESP32-C3 Mini to 4× MAX7219 wiring and pinout](../docs/wiring-pinout.svg)

## Wiring

| ESP32-C3 Mini | MAX7219 chain |
|---|---|
| `5V` | `VCC` |
| `GND` | `GND` |
| `GPIO6` | `DIN` |
| `GPIO4` | `CLK` |
| `GPIO5` | `CS / LOAD` |

`HARDWARE_TYPE = MD_MAX72XX::FC16_HW`, `MAX_DEVICES = 4`.

Optional BLE media controls use the onboard **BOOT button on GPIO9** (active-low, internal pull-up) — no display wiring changes. GPIO9 is a strapping pin used only as an input; do not hold it during reset unless entering download mode. Set `BLE_BUTTON_PIN` to `-1` in `ble_companion_config.h` to disable the button.

## Secrets

`wificlock_c3/cloud_secrets.h` is gitignored and never committed. Copy `cloud_secrets.example.h` and fill in:

```cpp
#define WIFI_SSID "YOUR_WIFI_SSID"      // 2.4 GHz only
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#define CLOUD_SYNC_URL "https://YOUR-WORKER.workers.dev/api/device/sync"
#define CLOUD_DEVICE_TOKEN "your-device-token"
```

The real `cloud_secrets.h` in this workspace already contains the local Wi-Fi + device token. TX power is pinned to `WIFI_POWER_5dBm` because this board sits next to the AP; the default 19.5 dBm caused `AUTH_EXPIRE`.

## Build + flash + OTA

Arduino core `esp32:esp32` 3.3.12, `MD_MAX72XX` 3.5.1, `ArduinoJson` 7.4.3.

The firmware uses the **`Minimal SPIFFS (1.9MB APP with OTA)`** partition scheme (`PartitionScheme=min_spiffs`) — two 1.9 MB app slots. The first flash (or a board coming from the old 1.2 MB layout) must be over USB; after that updates go over the air.

```bash
# one-time USB flash (or normal local development)
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" wificlock_c3
arduino-cli upload  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" -p /dev/cu.usbmodemXXXX wificlock_c3
```

### Publishing an OTA release (free, no R2)

1. Bump `FIRMWARE_VERSION` in `wificlock_c3.ino`.
2. Run from `cloud/`:

```bash
FIRMWARE_NOTES="What changed in this release" npm run firmware:release
```

This compiles with the OTA partition scheme, copies `wificlock_c3-<version>.bin` + `manifest.json` into `web/public/firmware/` (served as static assets), builds the PWA and deploys the Worker.
3. In the web app open **Settings (gear) → Firmware update → Update clock**. The Worker sets `ota_status='requested'`; the clock picks up the `ota` object on its next sync, downloads, verifies SHA-256, flashes the inactive slot, reboots and reports the new version. Failure is reported as `failed` and the UI offers **Retry**. The update is never installed unless someone clicks the button.

Serial monitor at `115200` shows Wi-Fi/heap/state, `cloud: sync ok #N`, `ota: downloading / downloaded / sha256 / verified, rebooting`, and BLE logs (`ble: advertising as "MRPS Family Clock"`, pairing/encryption, ANCS/AMS discovery, CCCD subscriptions, notification/media/battery display lines). See `SETUP.md` for the iPhone pairing steps and `TESTING.md` §19 for the still-pending physical test checklist.

**Build `2.5.0-cloud`** (core 3.3.12, MD_MAX72XX 3.5.1, ArduinoJson 7.4.3): **1,436,515 bytes flash (73% of the 1.9 MB OTA slot)** and **58,712 bytes global RAM (17%)** with the BLE companion compiled in. This includes the NimBLE host/controller and all BLE clients; no cloud API or database changes were required.

## How cloud sync runs

- A dedicated FreeRTOS task (`cloudSync`, 16 KB stack) performs HTTPS POSTs, so TLS never freezes the LEDs.
- The main loop builds a small JSON request every 5 s (server `pollAfterMs`) and parses the response in place:
  - telemetry: `fw`, `nodeId` (WiFi MAC — unique per board), `rssi`, `heap`, `uptime`, `state`, `currentText`, `configVersion`, `calendarVersion`, `scheduleVersion`;
  - `acks` for cloud commands that started displaying (tracked per board so broadcast messages reach every clock once).
- The task queues the response back to the main loop, which applies:
  - **config** (`brightnessDay`, `brightnessNight`, `clockFlipX/Y`, `textFlipX/Y`), versioned;
  - **calendar** (birthdays + 2027 holidays), versioned, fetched once;
  - **schedules** (daily messages at a chosen IST hour/minute for every day / weekdays / weekends, with a `repeatCount` 1–6), fetched when their version changes and evaluated on-device once per matching day; they still fire if the cloud is briefly offline;
  - **commands** (`show_message`, with `repeatCount` 1–6; legacy `durationSec` mapped 15s→1×, 30s→2×, 45s→3×, 60s→4×) → appended to the existing 10-slot priority-aware manual queue; if the queue is full the command is ACKed `failed`.
- When a cloud message starts scrolling, the clock queues an ACK with status `displayed`; the next sync reports it. The dashboard then moves the activity from `Sending` to `Displayed`.
- If Wi-Fi/Cloudflare is down, the clock keeps running locally (NTP, weather, cached birthdays/config) and retries on the next poll.

## Preserved original logic

Priority per frame: **manual/cloud queue → BLE overlay → birthday → holiday → morning weather → status**. Cloud/manual/scheduled messages always finish before a BLE overlay starts; the BLE overlay then applies its own priority (critical battery → incoming call/important → normal notification → media).

- **Repeat-count messages (2.4.0+):** custom/cloud/scheduled messages are shown a fixed number of complete cycles (`repeatCount` 1–6) instead of a timer in seconds. A cycle is one full scroll pass for text wider than 32 px, or a 2.5 s centered hold (`SHORT_MESSAGE_HOLD_MS`) for text that fits. Every cycle is separated from the next and from the clock by a fixed 160 ms blank beat (`MESSAGE_EXIT_BLANK_MS`) — never cut off mid-letter, deterministic for any text length, and the same logic runs for daily schedules. The clock returns as a crisp static face; the next second resumes rolling seconds.
- **Timed scenes** (birthday/holiday/weather/status) still use a duration; on expiry they finish their current scroll pass, blank for 160 ms, then return to the clock or the next queued message.
- **OTA retry (2.3.2+):** download GET retries up to 3 times if a cold-edge response omits `Content-Length` / fails header size check.
- **Stutter-free scrolling (2.4.3+):** messages are pre-rendered into a column buffer once (`buildScrollColumns` → `scrollColumns`), so each 40 ms frame is a tiny blit with no font lookups. The display loop is raised to FreeRTOS priority 2 above the cloud/weather/OTA HTTPS tasks (priority 1) on the single-core C3, USB serial uses `setTxTimeoutMs(0)` so host backpressure can never block the loop, and weather fetches run in a background `weatherTask` instead of the main loop.
- Clock face: retro rolling seconds (`drawSecondsRoll`) — only changed digits roll upward, 5 steps × 40 ms; each LED picks exactly one source pixel from the old/new digit strip; unchanged tens stay static; NTP jumps snap without animation.
- Birthdays: `HAPPY BIRTHDAY <NAME>`, 12 s, repeats every 60 s while idle.
- Holidays: `TODAY <TITLE>`, 10 s, repeats every 30 s while idle; skipped on a birthday.
- Weather: fetched 06:00–12:00 IST every 30 min, skipped on birthdays.
- Holidays are matched on month/day **and year** (2027 list), so a stale list will not fire in another year; birthdays remain month/day.
- Days with `2nd/4th Saturday Bank Closed` (category `bank`) also produce `TODAY 2ND SATURDAY BANK CLOSED` every 30 s while idle, like the old sketch did.
- Before the first calendar sync, the five fallback birthdays still work; holidays stay empty until the calendar arrives.

## Bluetooth companion (BLE, 2.5.0-cloud)

The ESP32-C3 advertises as a connectable BLE accessory named **`MRPS Family Clock`** and acts as a BLE peripheral while the iPhone connects as central and exposes standard Apple services on its GATT server. No custom iPhone app, Shortcuts, cloud API or extra iPhone permissions are used. The clock, Wi-Fi, weather, cloud sync, OTA and MAX7219 behavior remain independent of the phone: if the phone is away, the clock keeps running and the accessory resumes advertising.

### Stack and framework choice

- **NimBLE only** — the ESP32-C3 Arduino core 3.3.12 / ESP-IDF 5.5 build ships NimBLE (`CONFIG_BT_NIMBLE_ENABLED=1`) and links it via `-lbt`; Bluedroid is not used or mixed in.
- The firmware uses the **NimBLE C API directly** instead of the Arduino `BLEDevice` wrapper. The wrapper forces `sm_bonding=0` and hides the GATT-client CCCD/descriptor flow needed for ANCS/AMS; direct NimBLE lets us set bonding/pairing, NVS bond persistence, security initiation and GATT discovery cleanly.
- Protocol flows follow Apple's ANCS/AMS specification and Espressif's official NimBLE ANCS / BLE AMS examples (including the ANCS Data Source-before-Notification Source subscription order and the AMS 500 ms delay between Remote Command and Entity Update CCCD writes).

### Modules

| File | Responsibility |
|---|---|
| `ble_companion.h/.cpp` | NimBLE init, advertising, GAP/security, bonding + repeat-pairing handling, service discovery state machine, CCCD subscriptions, Service Changed rediscovery, GATT-client serialization, BOOT button gestures, BLE status print |
| `ancs_client.h/.cpp` | ANCS Control Point requests, Notification Source events, fragmented Data Source assembly, standard Get App Attributes name resolution with cache, timeouts, dedupe keys |
| `ams_client.h/.cpp` | AMS Remote Command (supported-command verification + button commands), Entity Update subscriptions, truncated-value Entity Attribute reads, player/track/queue parsing, media display text and elapsed-position calculation |
| `notification_manager.h/.cpp` | ANCS UID dedupe, added/modified/removed handling, silent/pre-existing filtering, strict system low-battery detection, notification formatting and app-name mapping |
| `ble_battery.h/.cpp` | Optional standard Battery Service (`0x180F/0x2A19`) handling plus strict notification fallback, thresholds, state-change display and critical reminders |
| `display_priority_manager.h/.cpp` | Fixed-size priority queue, duplicate suppression, text sanitization, tag-based cancellation for removed/updated notifications |
| `ble_companion_config.h` | Compile-time timings, thresholds, queue sizes, device name and button pin |
| `wificlock_c3.ino` | `STATE_BLE` overlay using the existing scroll/pass-completion engine; scheduler hook and `bleCompanionLoop()` in the main loop |

### Services and behavior

- **Connect / pair / bond:** advertises on boot; on connect calls `ble_gap_security_initiate()`. Bonding uses NimBLE's NVS-backed store; reconnects reuse the bond, and a repeat-pairing event replaces the stale bond. Advertising resumes after disconnects/failures.
- **GATT Service Changed (`0x1801/0x2A05`):** indicates when iPhone services appear/disappear (e.g. AMS changing with the active media app). The firmware subscribes with indications, drains any in-flight ATT procedure, then rediscovers/re-subscribes ANCS/AMS/Battery.
- **ANCS (`7905F431-…`):** subscribes Data Source first, then Notification Source; requests App Identifier, Title, Subtitle, Message, MessageSize, Date and action labels; resolves DisplayName via standard Get App Attributes (cached per app). Handles Added/Modified/Removed events, dedupes by UID, ignores pre-existing history (no replay and no extra requests), suppresses silent notifications from display, and formats app-specific messages (calls, messages, email, generic). Notification actions are read/logged only; nothing is performed automatically.
- **AMS (`89D3502B-…`):** subscribes Remote Command CCCD, waits 500 ms, enables Entity Update CCCD, then subscribes Track/Player/Queue attributes. Handles truncated Entity Updates by writing `(entity, attr)` to Entity Attribute and reading the full value. Displays `PLAYING` / `PAUSED` / `REWINDING` / `FAST FORWARDING` / `STOPPED` with title, artist, album, player/app name, duration and elapsed position.
- **Media controls:** BOOT button GPIO9 — single click play/pause, double click next track, long press previous track. Commands are only sent when the iPhone's supported-remote-commands notification lists that command ID (`Play=0`, `Pause=1`, `TogglePlayPause=2`, `NextTrack=3`, `PreviousTrack=4`); if the list is not known yet or the command is unsupported, nothing is sent and the reason is logged.
- **Battery:** tries standard Battery Service `0x180F/0x2A19` (read every 60 s and notifications when exposed). Most iPhones do **not** expose this service; the firmware logs that and falls back only to strict system low-battery detection from `com.apple.springboard` ANCS notifications whose wording matches a low-battery alert. Threshold text: `≤20% LOW BATTERY - CHARGE PHONE`, `≤10% CRITICAL BATTERY`, `≤5% CHARGE NOW`. Notification-derived alerts are shown on state change / fresh notification, repeat every 10 min while critical, and expire after 30 min of no fresh notification so a stale warning cannot repeat forever after charging. Arbitrary third-party message text is never treated as battery state, and percentages are never fabricated (no `%` when the alert has no number).

### Display integration

- New timed state `STATE_BLE` reuses the existing pre-rendered scroll engine and clean exit: the current message finishes its scroll pass, blanks for 160 ms, then returns to the clock or the next queued message.
- Display order: **active cloud/manual/scheduled message finishes first** → then highest-priority queued BLE item: **critical battery (4) > incoming call/important notification (3) > new notification (2) > media (1)** → otherwise the normal clock/timed scenes. A higher-priority BLE event preempts a lower-priority BLE/timed scene; an incoming important event does not cut a cloud/manual message mid-letter.
- Text is sanitized to the MAX7219 alphabet (A–Z, 0–9, limited punctuation) and capped at 120 characters. Queue is 8 items; removed notifications clear their queued display item, and modified notifications replace it.

### Configurable values (`ble_companion_config.h`)

| Constant | Default | Meaning |
|---|---|---|
| `BLE_DEVICE_NAME` | `MRPS Family Clock` | Advertised GAP name |
| `BLE_MEDIA_SHOW_MS` / `BLE_NOTIFICATION_SHOW_MS` / `BLE_IMPORTANT_SHOW_MS` / `BLE_BATTERY_SHOW_MS` | 8 s / 8 s / 12 s / 12 s | Overlay minimum durations |
| `BLE_BATTERY_REMIND_MS` | 10 min | Critical reminder interval |
| `BLE_BATTERY_LOW_PCT` / `BLE_BATTERY_CRITICAL_PCT` / `BLE_BATTERY_CHARGE_NOW_PCT` | 20 / 10 / 5 | Battery thresholds |
| `BLE_BATTERY_NOTIFICATION_VALID_MS` | 30 min | Expiry for notification-only fallback |
| `BLE_MEDIA_SETTLE_MS` | 250 ms | Debounce for AMS metadata bursts |
| `BLE_BUTTON_PIN` | 9 | BOOT button pin (`-1` disables) |
| `BLE_DISPLAY_QUEUE_SIZE` / `BLE_ANCS_PENDING_MAX` / `BLE_TEXT_MAX_LEN` | 8 / 8 / 120 | Queue/limits |

### Verification status

Firmware `2.5.0-cloud` **compiles cleanly** (see build stats above) and the BLE protocol/state-machine code was reviewed against the standard ANCS/AMS formats and Espressif examples. **Physical iPhone testing has not been performed yet** — pairing prompts, ANCS authorization, real notification/media payloads, supported-command reports, Battery Service availability, low-battery alerts, reconnect/Service Changed, and WiFi+BLE coexistence/RAM headroom on a live board are all pending; exact test steps are in `SETUP.md` §6 and `TESTING.md` §19. Known iOS limitations (AMS is absent when no media app is active, ANCS forwarding is controlled by iOS notification settings, system low-battery alerts are not guaranteed, Battery Service is usually not exposed) are inherent to the standard Apple services and are not bypassed.
