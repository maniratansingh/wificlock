# Family Clock — complete setup & configuration guide

Everything needed to build an **MRPS Family Clock** from a bare ESP32-C3 Mini and 4× MAX7219 modules, deploy the free Cloudflare backend, flash one or many clocks, and run OTA updates.

> Built by **[Mani Ratan Singh (MRPS)](https://mrps.in)**. The web UI is built with **May UI** (`@adit_firdaus/may-ui`).
>
> **Live app:** https://singh-family-clock.maniratanpratapsingh.workers.dev  
> **Management page:** https://singh-family-clock.maniratanpratapsingh.workers.dev/manage *(password is a Cloudflare Worker secret, never stored in this repo)*

---

## 1. What you need

### Hardware (per clock)
- **ESP32-C3 Mini** development board (4 MB flash, USB-C, native USB-Serial/JTAG)
- **4 × MAX7219 8×8 LED matrix modules** — daisy-chainable `FC16_HW` style (32×8 pixels total)
- **5 V power** for the LED chain + common ground
- Jumper wires / dupont wires, USB-C data cable for first flash
- Recommended: **74AHCT125** level shifter (3.3 V → 5 V logic) and **470 µF + 0.1 µF** capacitors at the first MAX7219 module for stable power
- Onboard **BOOT button (GPIO9)** — used as the optional BLE media-control button; no extra wiring needed (any active-low momentary button GPIO9→GND works)
- Optional: 3D-printed/acrylic frame

### Software
- **Arduino IDE** or **`arduino-cli`**
- ESP32 Arduino core **3.3.12**
- Libraries: **MD_MAX72XX 3.5.1**, **ArduinoJson 7.4.3**
- Node.js + npm (for the Cloudflare Worker / PWA)
- Cloudflare account on the **free plan** (no card required) + `wrangler` (installed via `npm install` in `cloud/`)

---

## 2. Wiring & pinout

![ESP32-C3 Mini to 4× MAX7219 wiring and pinout](docs/wiring-pinout.svg)

> Pin labels are what matter — the physical order of header pins varies between ESP32-C3 Mini board revisions. Match the labels printed on your board.

| ESP32-C3 Mini | MAX7219 chain (first module) | Notes |
|---|---|---|
| `5V` | `VCC` | 5 V supply for the whole chain |
| `GND` | `GND` | Common ground is mandatory |
| `GPIO6` | `DIN` | Data in — firmware `DATA_PIN = 6` |
| `GPIO4` | `CLK` | Clock — firmware `CLK_PIN = 4` |
| `GPIO5` | `CS` / `LOAD` | Chip select — firmware `CS_PIN = 5` |

**Daisy-chain the four modules:** connect each module's **OUT** (`5V`, `GND`, `DOUT`, `CLK`, `CS`) to the next module's **IN** (`VCC`, `GND`, `DIN`, `CLK`, `CS`).
- First module's `DIN` comes from **ESP32 GPIO6**.
- `DIN → DOUT → DIN` flows from module #1 → #2 → #3 → #4.
- Power and ground pass through all four modules.
- All modules are `MD_MAX72XX::FC16_HW`, `MAX_DEVICES = 4`.

```text
ESP32-C3 Mini              MAX7219 #1          #2          #3          #4
 5V   ───────────────────► VCC ──────────────► VCC ───────► VCC ───────► VCC
 GND  ───────────────────► GND ──────────────► GND ───────► GND ───────► GND
 GPIO6 ──────────────────► DIN    DOUT ──────► DIN  DOUT ─► DIN  DOUT ─► DIN
 GPIO4 ──────────────────► CLK ──────────────► CLK ───────► CLK ───────► CLK
 GPIO5 ──────────────────► CS  ──────────────► CS  ───────► CS  ───────► CS
```

**Pin safety**
- Avoid strapping pins **GPIO2 / GPIO8 / GPIO9** for display outputs. **GPIO9** is used only as the optional active-low BOOT/media-control button input (internal pull-up); holding it during reset enters download mode.
- Leave USB pins **GPIO18 / GPIO19** and UART **GPIO20 / GPIO21** alone.
- Free pins (check your board for onboard LED usage): **GPIO0, GPIO1, GPIO3, GPIO7, GPIO10**.
- Display wiring is hardware FSPI at 8 MHz on **GPIO4/5/6** with a software bit-bang fallback.

**If the display shows flicker or dim LEDs:** use shorter/thicker 5 V and GND wires, add 470 µF + 0.1 µF near the first module, and use a 74AHCT125 level shifter on DIN/CLK/CS. If the clock or text appears flipped/upside down, fix it in the web app **Settings** (flip switches) — no rewiring needed.

---

## 3. Cloud setup (one time, free plan)

The backend is a single Cloudflare Worker + D1 database + static assets. No R2, no paid features, no card.

```bash
git clone https://github.com/maniratansingh/wificlock.git
cd wificlock/cloud
npm install
npx wrangler login
```

### 3.1 Create your own D1 database (skip if using the existing deployment)
`wrangler.jsonc` already contains the live deployment's `database_id`. For your own Cloudflare account:

```bash
npx wrangler d1 create singh-family-clock-db
# copy the printed database_id into cloud/wrangler.jsonc → d1_databases[0].database_id
```

### 3.2 Apply all database migrations

```bash
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0001_init.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0002_birthdays.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0003_holidays_2027.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0004_ota.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0005_schedules.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0006_repeat_count.sql
npx wrangler d1 execute singh-family-clock-db --remote --file=migrations/0007_multi_clock.sql
```

(Or use `npm run db:migrate:remote` if applying via Wrangler migrations; the numbered files are the source of truth.)

### 3.3 Set secrets (never commit these)

Generate a strong device token and choose a management password:

```bash
# Device token (shared by all clocks) — generate with: openssl rand -hex 24
npx wrangler secret put DEVICE_TOKEN

# Management page password (used at /manage)
npx wrangler secret put ADMIN_PASSWORD
```

Also put `DEVICE_TOKEN` in `cloud/.dev.vars` only if running the Worker locally. `cloud/.dev.vars` is gitignored.

### 3.4 Build and deploy

```bash
npm run build
npx wrangler deploy
```

Your app will be live at `https://<worker-name>.<your-subdomain>.workers.dev` and management at `/manage`.

---

## 4. Configure the clock firmware secrets

The firmware reads Wi-Fi and cloud credentials from `wificlock_c3/cloud_secrets.h` — **gitignored, never committed**.

```bash
cp wificlock_c3/cloud_secrets.example.h wificlock_c3/cloud_secrets.h
```

Edit `cloud_secrets.h`:

```cpp
#define WIFI_SSID "YOUR_WIFI_SSID"          // must be 2.4 GHz Wi-Fi
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#define CLOUD_SYNC_URL "https://<your-worker>.workers.dev/api/device/sync"
#define CLOUD_DEVICE_TOKEN "same-token-as-DEVICE_TOKEN-secret"
```

- The device token must match the Worker `DEVICE_TOKEN` secret.
- Wi-Fi must be **2.4 GHz** (ESP32-C3 does not support 5 GHz).
- Do not share or commit `cloud_secrets.h`; generated `.bin` files embed the token and are also gitignored (`cloud/web/public/firmware/*.bin`).

---

## 5. Flash the first clock over USB

In Arduino IDE: board **ESP32C3 Dev Module**, **USB CDC On Boot: Enabled**, **Partition Scheme: Minimal SPIFFS (1.9 MB APP with OTA)**, core `esp32:esp32` 3.3.12, libraries MD_MAX72XX 3.5.1 + ArduinoJson 7.4.3.

Or use `arduino-cli` from the repository root:

```bash
# 1. Compile
arduino-cli compile \
  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" \
  wificlock_c3

# 2. Upload over USB (use the port of the new board)
#    macOS: /dev/cu.usbmodemXXXX · Linux: /dev/ttyACM0 / /dev/ttyUSB0 · Windows: COMx
arduino-cli upload \
  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" \
  -p /dev/cu.usbmodemXXXX \
  wificlock_c3
```

If your board isn't detected, hold **BOOT (GPIO9)**, tap **RESET**, then release BOOT and upload again.

Serial monitor at **115200** should show:

```text
MRPS Family Clock 2.5.0-cloud booting...
Connecting to WiFi: <your-wifi>
ble: NimBLE companion starting as "MRPS Family Clock"
ble: host synced; starting advertising
ble: advertising as "MRPS Family Clock"
Cloud sync ready (poll 5000 ms), free heap ...
WiFi <wifi>  IP ...  RSSI ... dBm  heap ...
Clock fw 2.5.0-cloud  state CLOCK  cloud ok=1 fail=0 ...
BLE connected=0 encrypted=0 ancs=0 ams=0 battery=-1% pending=0 heap ...
```

The display starts with the retro rolling-seconds clock and syncs automatically. If BLE fails to start for any reason, the firmware logs `WARNING: BLE companion failed to start; clock runs locally.` and the rest of the clock keeps working.

---

## 6. Bluetooth companion — pair with an iPhone (2.5.0-cloud)

Firmware `2.5.0-cloud` adds a standard BLE accessory using the ESP32-C3 **NimBLE** stack. It needs **no custom iPhone app, no Shortcuts, no cloud service and no extra permissions** beyond Bluetooth pairing and the standard iOS notification-sharing prompt. The clock keeps running (NTP, weather, cloud sync, schedules, OTA) when no phone is connected; the accessory simply resumes advertising.

> **Status:** `2.5.0-cloud` is compile-verified and protocol-reviewed, but **physical iPhone testing has not been done yet** — see `TESTING.md` §19 for the exact pending checklist and known iOS limits. Test over USB before publishing an OTA release.

### 6.1 Before pairing

- Flash `2.5.0-cloud` over USB first.
- Open Serial Monitor at **115200** and confirm these lines:
  ```text
  ble: NimBLE companion starting as "MRPS Family Clock"
  ble: host synced; starting advertising
  ble: advertising as "MRPS Family Clock"
  ```
- Keep the iPhone within ~1 m and make sure Bluetooth is on. The ESP32-C3 and phone use the standard Apple **ANCS** (notifications) and **AMS** (media) services; iOS decides what it shares.

### 6.2 Pair and allow notifications

1. On the iPhone open **Settings → Bluetooth**.
2. Under **Other Devices**, tap **MRPS Family Clock** → tap **Pair**. Keep the clock powered and nearby.
   - Serial should show `ble: connected (conn=…)`, then `ble: encryption/pairing established`, then `ble: discovering GATT services on iPhone`.
3. When iOS asks to allow notifications / share system notifications (the wording depends on the iOS version), tap **Allow**. ANCS notifications stay under iOS's control; the firmware never bypasses authorization.
4. Wait a few seconds for service discovery/subscription:
   ```text
   ble: GATT Service Changed found
   ble: ANCS found (notif=0x.... cp=0x.... data=0x....)
   ble: AMS found (remote=0x.... update=0x.... attr=0x....)
   ble: Battery Service 0x180F not exposed by phone (expected on most iPhones)
   ble: CCCD tag=0 ok
   ble: CCCD tag=1 ok
   ble: CCCD tag=2 ok
   ble: ANCS subscribed (notif=0x.... cp=0x.... data=0x....)
   ble: CCCD tag=3 ok
   ble: CCCD tag=4 ok
   ble: AMS notifications enabled, subscribing to entities
   ble: CCCD tag=5 unavailable        ← normal when no Battery Service exists
   ble: AMS supported remote commands (5): 0 1 2 3 4
   ble: AMS entity updates subscribed (track/player/queue)
   ble: service discovery complete
   ```
   Exact handles/tags and the supported-command list depend on the iPhone and the active app. `ANCS service not available` / `AMS service not available` can appear until iOS exposes the service (AMS appears when a media app is active; Service Changed triggers rediscovery).

**If pairing fails or no prompt appears:**
- Start with a clean bond: iPhone **Settings → Bluetooth → MRPS Family Clock → Forget This Device**; reset the clock (or erase bonds); toggle iPhone Bluetooth off/on; retry.
- If the clock was reflashed and its stored bond is stale, the firmware replaces the old bond on repeat pairing (`ble: old bond replaced for repeat pairing`).
- If the iPhone shows the clock only under **My Devices** without notifications, check iOS notification settings and (on iOS versions that show it) the accessory's **Share System Notifications** switch.
- If advertising is not visible in Serial, re-check the build/flash and that BLE was not disabled.

### 6.3 Test notifications, media and battery

- **Notification test:** keep the iPhone unlocked and trigger a notification from another device (message, WhatsApp, email, alarm). Serial should log `ble: ANCS added uid=… app=… name=…`, title/subtitle/message, then `ble: display notification -> …`; the LED matrix temporarily shows e.g. `WHATSAPP: <sender> - <message>`, `MESSAGES: …`, `INCOMING CALL: <caller>`. The standard ANCS Get App Attributes request resolves the app display name (cached per app), with a built-in mapping fallback. Modified notifications update the text; removed notifications cancel a queued copy and are forgotten so the UID can be used again.
- **Media test:** open Music/Spotify/YouTube and start playback. Serial should show `ble: AMS title: …`, `ble: AMS artist: …`, `ble: AMS playback state=1 …`, and the matrix shows `PLAYING: <title> - <artist> | <album> | <player> | 1:23/3:45`. Pause → `PAUSED: …`; stop/empty queue → `STOPPED…`. Duration/elapsed position comes from AMS PlaybackInfo/Track Duration; large seeks refresh the display, ordinary position ticks do not re-interrupt the clock.
- **Media controls:** with playback active, press the onboard **BOOT** button (GPIO9):
  - **single click** = play/pause,
  - **double click** = next track,
  - **long press** (≥700 ms) = previous track.
  Serial logs the gesture and `ble: AMS sending remote command <n>` only when the iPhone's supported-command notification included that ID; otherwise it logs that the command is not supported/not reported yet and sends nothing. If no media app is active, AMS may be unavailable.
- **Battery test:** if the iPhone actually exposes the standard Battery Service (`0x180F/0x2A19`), serial logs `ble: Battery Service 0x180F found …` and `ble: Battery Service level NN%` (read every 60 s plus notifications). Most iPhones do **not** expose it; prepare for `not exposed` and rely only on strict iOS system low-battery alerts:
  - `≤20%` → `LOW BATTERY [NN%] - CHARGE PHONE`
  - `≤10%` → `CRITICAL BATTERY NN% - CHARGE PHONE`
  - `≤5%` → `CHARGE NOW NN% - CHARGE PHONE`
  - Only notifications from `com.apple.springboard` with low-battery wording are accepted; third-party message text is never treated as battery state and a percentage is never invented. If iOS does not forward its low-battery alert over ANCS, no warning is shown (documented limitation — not a bug). Notification-derived alerts expire after 30 minutes without a fresh alert; critical alerts remind every 10 minutes while valid.
- **Reconnect test:** turn iPhone Bluetooth off/on or walk out of range and return. Serial should show `ble: disconnected reason=0x…; advertising again shortly`, then `ble: advertising as "MRPS Family Clock"`, then reconnect/encrypt/resubscribe. GATT Service Changed logs `ble: GATT Service Changed indication … -> rediscover` when iOS changes services.
- **Clock-unaffected test:** with the phone away or Bluetooth off, clock face, cloud messages, schedules, birthdays/holidays, weather and OTA continue normally.

### 6.4 Display behavior and priority

- BLE messages use a separate `STATE_BLE` state and the same scroll engine. A message always finishes its current scroll pass, blanks for 160 ms, then returns to the clock or the next queued item.
- **Cloud/manual/scheduled messages finish first** (never cut mid-letter). After that, BLE priority is:
  **critical battery > incoming call / important notification > new notification > media > clock/timed scenes**.
- Higher-priority BLE events preempt a lower-priority BLE or timed (birthday/holiday/weather/status) message; the preempted timed scene will repeat later on its normal schedule.
- Default overlay durations: media 8 s, normal notification 8 s, important/call 12 s, battery 12 s. Values are tunable in `wificlock_c3/ble_companion_config.h`. Text is uppercased/sanitized to the LED alphabet and capped at 120 characters.

### 6.5 Media controls and BOOT button

- GPIO9 is the onboard BOOT button, active-low with internal pull-up. No external wiring is required; an external momentary button GPIO9→GND also works.
- Gestures are debounced: click play/pause, double click next, long press previous. Commands are serialized with other GATT requests and only sent after the iPhone reports them as supported.
- To disable button controls, set `#define BLE_BUTTON_PIN -1` in `ble_companion_config.h`; media display/notifications still work.
- GPIO9 is a strapping pin: avoid holding BOOT during reset unless you intend to enter download mode.

### 6.6 Tunables (`wificlock_c3/ble_companion_config.h`)

| Constant | Default | Purpose |
|---|---|---|
| `BLE_DEVICE_NAME` | `MRPS Family Clock` | Name shown in iPhone Bluetooth settings |
| `BLE_MEDIA_SHOW_MS` / `BLE_NOTIFICATION_SHOW_MS` / `BLE_IMPORTANT_SHOW_MS` / `BLE_BATTERY_SHOW_MS` | 8000 / 8000 / 12000 / 12000 ms | Minimum display durations |
| `BLE_BATTERY_REMIND_MS` | 600000 ms (10 min) | Reminder interval while critical |
| `BLE_BATTERY_LOW_PCT` / `BLE_BATTERY_CRITICAL_PCT` / `BLE_BATTERY_CHARGE_NOW_PCT` | 20 / 10 / 5 | Thresholds |
| `BLE_BATTERY_NOTIFICATION_VALID_MS` | 1800000 ms (30 min) | Expiry for notification-only alerts |
| `BLE_MEDIA_SETTLE_MS` | 250 ms | AMS metadata debounce |
| `BLE_BUTTON_PIN` | 9 | BOOT button pin (`-1` disables) |
| `BLE_BUTTON_DEBOUNCE_MS` / `BLE_BUTTON_LONG_PRESS_MS` / `BLE_BUTTON_DOUBLE_MS` | 35 / 700 / 350 ms | Gesture timing |
| `BLE_DISPLAY_QUEUE_SIZE` / `BLE_ANCS_PENDING_MAX` / `BLE_TEXT_MAX_LEN` | 8 / 8 / 120 | Queue and text limits |

### 6.7 iOS limitations (standard services, not bypassed)

- **ANCS** is only delivered for apps and notification types iOS chooses to share; Focus modes, notification summaries, per-app settings, "Share System Notifications" and authorization prompts are controlled by iOS. Pre-existing notifications present at subscription time are intentionally skipped to avoid replaying history.
- **AMS** is not guaranteed to exist; it appears when a media app/player is active and can change dynamically (handled via GATT Service Changed). The iPhone decides which remote commands each app supports; the firmware only sends listed commands.
- **Battery Service** (`0x180F/0x2A19`) is usually not exposed by iPhones. The fallback depends on iOS forwarding its low-battery alert via ANCS, which is not guaranteed; the clock never infers battery state from arbitrary text or fabricates a percentage.
- Notification actions (positive/negative labels) are read and logged for diagnostics only; no call rejection or notification action is performed automatically.
- BLE audio/media routing, custom notification actions, history sync and background guarantees are out of scope.

---

## 7. Add more clocks (2, 23, …)

**Flash the exact same firmware + the same `cloud_secrets.h` to every board.** No per-device code or cloud configuration is needed.

- Each board sends its MAC address as `nodeId` on first sync and registers itself in `clock_nodes`.
- Every message, daily schedule, brightness/flip setting, calendar and OTA update is **broadcast to all registered boards**.
- The Worker tracks per-board delivery (`clock_deliveries`) so each clock receives each message exactly once, in FIFO order.
- New boards do not replay old history — they only receive messages sent after they register.

Verify registration in the web UI:
- **Management page:** `https://<worker>/manage` → All clocks lists each MAC, online status, firmware, Wi-Fi RSSI and uptime.
- Advanced family page status also shows `x/y clocks online`.

### Multi-clock capacity note (free plan)
At the current **5-second polling** interval each clock uses ~17,280 Worker requests/day and ~2 D1 row writes per sync. Two clocks are comfortable on the Cloudflare free plan (~35k requests/day). 23 clocks polling Cloudflare directly every 5 s would exceed free daily limits (~397k requests/day vs 100k; ~795k D1 writes/day vs 100k) and start failing until quota reset. For 23 clocks with instant mirroring on the free plan, a **master/satellite** local relay or slower polling is the next planned optimization (see `TESTING.md`). Management/UI, broadcast, and OTA logic already handle any number of boards.

---

## 8. Use the family page

Open the Worker URL in any browser (phone or desktop).

- **Light / dark:** sun/moon icon top-right; light is the default, choice is remembered per device.
- **Send a message:** type text, choose **Repeat 1× / 2× / 3× / 4× / 6×**, then **Preview & send** → in the confirmation dialog choose **Send as** (8 avatars or type your own name) → **Confirm & send**.
  - Each repeat is one full scroll pass (or a 2.5 s hold if the message fits the screen); a fixed 160 ms blank beat separates repeats and the clock. Messages never cut off mid-letter.
  - Messages play strictly in the order sent (FIFO).
- **Daily messages:** **Schedule** button → add text + IST time + days (Every day / Weekdays / Weekends) + repeat count. Stored in the cloud and evaluated on-device even if Wi-Fi/cloud is briefly offline.
- **Family activity:** shows only the latest 10 messages (old ones are automatically pruned); tap a row to replay it in the live preview.
- **Settings** (visible button): day/night brightness (automatic by IST 06:00–20:00 day / 20:00–06:00 night), clock/text flip switches, **Advanced mode**.
- **Advanced mode** (off by default): reveals Online badge, clocks online, Wi-Fi RSSI / Last sync / Firmware metrics, repeat counts, and the firmware update section.

---

## 9. Management page (`/manage`)

Open `https://<worker>/manage`.

- Enter the password you set as the `ADMIN_PASSWORD` Worker secret. The password is stored only in Cloudflare, never in the repository; the browser keeps it in `sessionStorage` for the tab and the **Lock** button clears it.
- **Clocks card:** online / total, registered/offline badges.
- **Firmware card:** latest published version, notes, on-latest count, one-click **Update all clocks** (shows update requested / retry on failure; disabled once every clock is on latest).
- **All clocks:** each board's MAC, online/last check-in, Wi-Fi RSSI, uptime, state, firmware badge, and **Update pending** if behind.
- Auto-refreshes every 5 s; has **Refresh**, **Lock**, **Clock** back link and light/dark toggle.

Reset/change the management password any time with:

```bash
cd cloud
npx wrangler secret put ADMIN_PASSWORD
```

---

## 10. Publish an OTA firmware update

1. Bump `FIRMWARE_VERSION` in `wificlock_c3/wificlock_c3.ino` (e.g. `2.5.0-cloud` → `2.5.1-cloud`).
2. From `cloud/`:

```bash
FIRMWARE_NOTES="What changed in this release" npm run firmware:release
```

This compiles `wificlock_c3` with the OTA partition scheme, writes `web/public/firmware/wificlock_c3-<version>.bin` + `manifest.json` (version, file, SHA-256, size, notes), builds the PWA and deploys the Worker. Generated `.bin` files are gitignored because they embed the device token.

3. Trigger the update:
   - **Management page → Firmware → Update all clocks**, or
   - family app → **Settings → Advanced mode → Firmware update → Update clock**.

Every clock still on older firmware receives the OTA job on its next sync, downloads the `.bin` from Cloudflare static assets, verifies SHA-256, flashes the inactive 1.9 MB slot and restarts. Failure is reported once and can be retried. The group update is marked **done** once all real boards report the new version; offline clocks update automatically when they reconnect.

> **BLE build note:** `2.5.0-cloud` adds BLE, so test it over USB first (including pairing, WiFi coexistence and free heap). Once verified, publish with the same pipeline; the OTA slot usage is ~73% (1,436,515 bytes), which fits the 1.9 MB layout.

Serial log shows: `ota: downloading …`, `ota: downloaded … sha256 …`, `ota: verified, rebooting into new firmware`.

---

## 11. Troubleshooting

| Problem | Fix |
|---|---|
| Board not found on USB | Use a data USB-C cable; hold BOOT (GPIO9) + tap RESET to enter download mode; check `/dev/cu.usbmodem*` / `COMx` |
| Wi-Fi won't connect | Use a **2.4 GHz** SSID; check `WIFI_SSID` / `WIFI_PASS` in `cloud_secrets.h`; board TX power is pinned to 5 dBm in firmware for reliability |
| Clock shows `NO WIFI` / `SYNCING TIME` | Normal transient status; check router 2.4 GHz and Worker URL/token |
| Display flickers / dim | Thicker shorter 5 V + GND wires, 470 µF + 0.1 µF near first module, 74AHCT125 level shifter |
| Clock/text upside down or mirrored | Settings → flip switches (vertical/horizontal) |
| Clock not listed on `/manage` | Needs firmware **2.4.6-cloud or newer** (sends MAC `nodeId`); reflash latest USB build |
| `/manage` says password not configured | Run `npx wrangler secret put ADMIN_PASSWORD` then redeploy |
| OTA failed once | Use **Retry update**; firmware retries downloads automatically on cold-cache responses |
| Messages repeating/cut off | Use repeat counts (1×–6×); scroll passes always complete with a 160 ms blank beat |
| Activity list too long | Automatic — only latest 10 messages are kept in D1 and shown |
| Clock face turns off / dim at night | Normal auto dimming 06:00–20:00 day / 20:00–06:00 night, adjustable in Settings |
| `MRPS Family Clock` not listed in iPhone Bluetooth | Confirm Serial logs `ble: advertising as "MRPS Family Clock"`; keep phone within ~1 m; toggle Bluetooth; reset clock; flash 2.5.0-cloud |
| iPhone pairing fails / no notification prompt | Forget `MRPS Family Clock` on the iPhone, reset clock, retry; allow notifications and **Share System Notifications** when prompted; check iOS notification settings |
| BLE connected but no notifications show | iOS only shares authorized apps/notification types (`ble: ANCS subscribed` must appear in Serial); check Focus/notification settings and accessory notification sharing; do not expect history replay |
| Media controls do nothing | Start playback in Music/Spotify/etc. first; commands are only sent when the iPhone's supported-command list includes them; AMS may be absent with no active player |
| No low-battery warning | Expected on most iPhones: Battery Service `0x180F/0x2A19` is usually not exposed and iOS may not forward its system low-battery alert via ANCS. The firmware never fabricates a warning; see `TESTING.md` §19 |
| BLE build reports low heap / crashes | This build is hardware-untested: roll back via USB to 2.4.6-cloud; check `BLE connected=... heap=...` serial status and report the log |

---

## 12. More docs

- [`README.md`](README.md) — project overview, architecture, quick start
- [`cloud/README.md`](cloud/README.md) — Worker/D1 API, endpoints, device sync contract, deployment
- [`wificlock_c3/README.md`](wificlock_c3/README.md) — firmware internals, sync behavior, preserved clock logic
- [`TESTING.md`](TESTING.md) — full hardware/cloud/OTA test log
- [`docs/wiring-pinout.svg`](docs/wiring-pinout.svg) — wiring & pinout diagram
