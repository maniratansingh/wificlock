# ESP32-C3 Mini Family Clock firmware (cloud sync) · MRPS

Part of **Family Clock by [MRPS — Mani Ratan Singh](https://mrps.in)**.

`wificlock_c3.ino` is the ESP32-C3 Mini + 4× MAX7219 (32×8) firmware, currently **`2.5.10-cloud`**. It keeps the original clock, NTP, weather, scrolling, birthday/holiday and priority logic, adds a small Cloudflare sync client, and adds a **BLE companion** (NimBLE): Bluetooth pairing, notification sharing (the iPhone Allow-gated feature), and standard Now Playing music information (no Allow prompt needed; works with Apple Music). The local web server/HTML dashboard has been removed — the family UI and `/manage` page live in `cloud/`.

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

`HARDWARE_TYPE = MD_MAX72XX::FC16_HW`, `MAX_DEVICES = 4`. No extra hardware is needed for the BLE companion; GPIO9 is left free (strapping pin).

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

Serial monitor at `115200` shows Wi-Fi/heap/state, `cloud: sync ok #N`, `ota: downloading / downloaded / sha256 / verified, rebooting`, and BLE logs (`ble: advertising as "MRPS Family Clock"`, pairing/encryption, ANCS discovery, CCCD subscriptions, notification display lines). See `SETUP.md` §6 for the iPhone pairing steps and `TESTING.md` §19 for the still-pending physical test checklist.

**Build `2.5.10-cloud`** (core 3.3.12, MD_MAX72XX 3.5.1, ArduinoJson 7.4.3): **1,439,871 bytes flash (73% of the 1.9 MB OTA slot)** and **58,480 bytes global RAM (17%)** with the BLE companion compiled in. This includes NimBLE host/controller, ANCS and AMS clients, the compact 3×5 music/notification page renderer, and the bootloader rollback/staged-OTA hooks.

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

Priority: **manual/cloud queue → BLE notification overlay → Now Playing screen / clock → birthday → holiday → morning weather → status**. While music is playing, the persistent `STATE_MUSIC` Now Playing screen replaces the clock and suppresses BLE notifications (they resume after playback stops). Cloud/manual messages still finish before a BLE notification overlay starts; the BLE overlay priority is **incoming call/important notification (12 s) > normal notification (8 s)**.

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

## Bluetooth companion (BLE, 2.5.10-cloud)

**Scope:**

1. **Pair / Connect** — the iPhone pairing prompt.
2. **Share Notifications** — the iPhone notification-sharing allow.
3. **Now Playing music information** — Apple's standard media service (AMS). It needs **no Allow prompt**; it becomes available while a media app is active. Apple Music provides title, artist, album, player name, playing/paused/stopped state and time position. This is information display only.

There is **no** music control button feature, **no** battery Service/percentage/low-battery feature, **no** BOOT-button feature, and **no** notification reply/action feature. The clock, Wi-Fi, weather, cloud sync, OTA and MAX7219 behavior remain independent of the phone: if the phone is away, the clock keeps running and the accessory resumes advertising.

### Stack and framework choice

- **NimBLE only** — the ESP32-C3 Arduino core 3.3.12 / ESP-IDF 5.5 build ships NimBLE (`CONFIG_BT_NIMBLE_ENABLED=1`) and links it via `-lbt`; Bluedroid is not used or mixed in.
- The firmware uses the **NimBLE C API directly** instead of the Arduino `BLEDevice` wrapper. The wrapper forces `sm_bonding=0` and hides the GATT-client CCCD/descriptor flow needed for notifications/media; direct NimBLE lets us set bonding/pairing, NVS bond persistence, security initiation and GATT discovery cleanly.
- Notification flow follows Apple's ANCS specification and Espressif's official NimBLE ANCS example (including subscribing Data Source before Notification Source). Music info follows the standard Apple AMS flow and Espressif's BLE AMS example (Remote Command CCCD, 500 ms delay, Entity Update CCCD, Track/Player/Queue subscriptions, Entity Attribute reads for truncated values).

### Modules

| File | Responsibility |
|---|---|
| `ble_companion.h/.cpp` | NimBLE init, advertising, GAP/security, bonding + repeat-pairing handling, discovery of GATT Service Changed + ANCS + AMS, CCCD subscriptions, Service Changed rediscovery, GATT-client serialization |
| `ancs_client.h/.cpp` | ANCS Control Point requests, Notification Source events, fragmented Data Source assembly, standard Get App Attributes name resolution with cache, timeouts, pending queue |
| `ams_client.h/.cpp` | AMS Entity Update/Entity Attribute handling, playback/track/player/queue metadata parsing, snapshot API (`AmsNowPlaying`) for elapsed-position calculation (no remote commands sent) |
| `notification_manager.h/.cpp` | ANCS UID dedupe, added/modified/removed handling, silent/pre-existing filtering, one-page short notification formatting; ignores SMS/iMessage/WhatsApp/mail/chat messages and suppresses notifications during playback |
| `display_priority_manager.h/.cpp` | Fixed-size priority queue, duplicate suppression, text sanitization, tag-based cancellation for removed/updated notifications |
| `ble_companion_config.h` | Compile-time notification/media durations, device name and queue limits |
| `wificlock_c3.ino` | `STATE_BLE` notification/media overlay using the existing scroll/pass-completion engine; scheduler hook and `bleCompanionLoop()` in the main loop |

### How notifications and Now Playing work

- **Connect / pair / bond:** advertises `MRPS Family Clock` with a 128-bit ANCS service solicitation in the advertising packet and the device name in the scan response (required for iPhone Settings discoverability). On connect calls `ble_gap_security_initiate()`. Bonding uses NimBLE's NVS-backed store; reconnects reuse the bond, and a repeat-pairing event replaces the stale bond. Advertising resumes after disconnects/failures.
- **GATT Service Changed (`0x1801/0x2A05`):** drains any in-flight GATT operation, then rediscovers/re-subscribes when iOS changes services.
- **ANCS (`7905F431-…`):** subscribes Data Source first, then Notification Source; requests App Identifier, Title, Subtitle, Message, MessageSize, Date and action labels; resolves DisplayName via standard Get App Attributes (cached per app). Handles Added/Modified/Removed events, dedupes by UID, ignores pre-existing history, suppresses silent notifications, and cancels/updates queued copies by UID.
- **Notification display (2.5.10):** only incoming/missed calls are displayed, as a compact one-page 3×5 `CALL <short>` (max 8 characters) with a short vertical roll-in/out (5 steps × 40 ms) and 12 s hold. **All other notifications are ignored completely** — SMS/iMessage, WhatsApp, mail, Telegram, Signal, Instagram, Slack, OTP parsing and every other app notification (Serial: `ble: notification ignored (only calls shown)`). Notifications (including calls) are suppressed while music is playing (`amsClientIsPlaying()`).
- **Now Playing screen (2.5.10):** when Apple Music (or another AMS media app) is playing/active, `STATE_MUSIC` replaces the clock persistently instead of timing out after 8 s. Same 32×8 page shows a very short song code (first word/article-stripped, up to 4 characters from the whole title compacted without spaces (e.g. Ik Junoon → IKJU, Naina → NAIN) with `M:SS`, 3 with `MM:SS`) on the left and elapsed time on the right. Elapsed seconds tick up with the same 3×5 digit vertical roll as the clock seconds (only changed digits roll, 5 steps × 40 ms); when the next song starts, the title rolls upward into the new title like the seconds flip. Stopping/clearing the queue restores the clock; pauses freeze the elapsed time. AMS attributes come from the standard Apple Media Service; no Allow prompt is needed; Apple Music supplies full data and third-party apps may expose less.
- **State priority:** clock and `STATE_MUSIC` are base states; timed scenes (birthday/holiday/weather/status), manual/cloud messages and BLE notifications can overlay them. `STATE_BLE` notifications finish their roll/blank beat before returning to the current base state (music if still active). `STATE_MUSIC` reasserts automatically after an overlay.
- **OTA safety:** `verifyRollbackLater()` defers image confirmation; `otaVerifyIfNeeded()` marks a new image valid after 30 s WiFi-connected uptime and rolls back at 180 s otherwise. Failed boots write an NVS attempt marker and report `otaStatus: failed` once. The Worker offers updates to a single canary clock at a time, requiring firmware match + known state + heap ≥ 60,000 + uptime ≥ 45 s before advancing.
- **Not implemented on purpose:** music control buttons/sending remote commands, Battery Service/percentage/low-battery detection, BOOT button actions, replies, notification actions, call answer/reject, chat/history access, message previews, and OTP parsing.

### Configurable values (`ble_companion_config.h`)

| Constant | Default | Meaning |
|---|---|---|
| `BLE_DEVICE_NAME` | `MRPS Family Clock` | Advertised GAP name |
| `BLE_MEDIA_SHOW_MS` | 8000 ms | Minimum display duration for Now Playing info |
| `BLE_NOTIFICATION_SHOW_MS` | 8000 ms | Minimum display duration for a normal notification |
| `BLE_IMPORTANT_SHOW_MS` | 12000 ms | Minimum display duration for incoming call / important notification |
| `BLE_MEDIA_SETTLE_MS` | 250 ms | Debounce for AMS metadata bursts |
| `BLE_DISPLAY_QUEUE_SIZE` / `BLE_ANCS_PENDING_MAX` / `BLE_TEXT_MAX_LEN` | 8 / 8 / 120 | Queue/limits |

### Verification status

Firmware `2.5.10-cloud` compiles cleanly (stats above). Physical verification on 30 Dec 2026 with iPhone 17 Pro + ESP32-C3 (`14:63:93:94:0d:f0`): iPhone Settings visibility via ANCS solicitation, pairing/encryption, ANCS + AMS discovery, Apple Music Now Playing (`Naina` metadata/elapsed time, music screen state `MUSIC`), compact call-only notification path, bootloader rollback with a bad image, and staged one-clock-at-a-time OTA. The second clock (`14:63:93:90:c4:f0`) was still offline in the old 2.5.0 boot loop and needs USB recovery before the staged rollout can complete. See `TESTING.md` §19.
