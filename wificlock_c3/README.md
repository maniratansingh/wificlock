# ESP32-C3 Mini Family Clock firmware (cloud sync) · MRPS

Part of **Family Clock by [MRPS — Mani Ratan Singh](https://mrps.in)**.

`wificlock_c3.ino` is the ESP32-C3 Mini + 4× MAX7219 (32×8) firmware, currently **`2.4.6-cloud`**. It keeps the original clock, NTP, weather, scrolling, birthday/holiday and priority logic, and adds a small Cloudflare sync client. The local web server/HTML dashboard has been removed — the family UI and `/manage` page live in `cloud/`.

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

Serial monitor at `115200` shows Wi-Fi/heap/state, `cloud: sync ok #N`, and `ota: downloading / downloaded / sha256 / verified, rebooting` lines.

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

Priority per frame: **manual/cloud queue → birthday → holiday → morning weather → status**, exactly as before.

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
