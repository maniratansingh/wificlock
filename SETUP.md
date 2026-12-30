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
- Avoid strapping pins **GPIO2 / GPIO8 / GPIO9** for the display. No extra hardware is needed for the BLE companion.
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
MRPS Family Clock 2.5.15-cloud booting...
Connecting to WiFi: <your-wifi>
ble: NimBLE companion starting as "MRPS Family Clock"
ble: host synced; starting advertising
ble: advertising as "MRPS Family Clock"
Cloud sync ready (poll 5000 ms), free heap ...
WiFi <wifi>  IP ...  RSSI ... dBm  heap ...
Clock fw 2.5.15-cloud  state CLOCK  cloud ok=1 fail=0 ...
BLE connected=0 encrypted=0 ancs=0 ams=0 pending=0 heap ...
```

The display starts with the retro rolling-seconds clock and syncs automatically. If BLE fails to start for any reason, the firmware logs `WARNING: BLE companion failed to start; clock runs locally.` and the rest of the clock keeps working.

---

## 6. Bluetooth companion — pair with an iPhone (2.5.15-cloud)

Firmware `2.5.15-cloud` adds a standard BLE accessory using the ESP32-C3 **NimBLE** stack:

- **Pair / Connect** — the iPhone Bluetooth pairing prompt.
- **Share Notifications** — the iPhone notification-sharing allow.
- **Now Playing music information** — Apple's standard media service (AMS). It needs **no Allow prompt**; it appears automatically while a media app is active. Apple Music (the iPhone default) supplies title, artist, album, player name, playing/paused/stopped state and time position.

There is **no** music-control button feature, **no** battery/percentage/low-battery feature, **no** BOOT-button feature and **no** reply/action feature. The clock keeps running (NTP, weather, cloud sync, schedules, OTA) when no phone is connected; the accessory resumes advertising.

> **Status:** `2.5.15-cloud` is verified on a physical ESP32-C3 + iPhone 17 Pro (pairing, ANCS/AMS, Apple Music Now Playing screen, compact notifications, automatic rollback, staged OTA) — see `TESTING.md` §19. The second clock still needs USB recovery from the old 2.5.0 boot loop.

### 6.1 Before pairing

- Flash `2.5.15-cloud` over USB first.
- Open Serial Monitor at **115200** and confirm these lines:
  ```text
  ble: NimBLE companion starting as "MRPS Family Clock"
  ble: host synced; starting advertising
  ble: advertising as "MRPS Family Clock"
  ```
- Keep the iPhone within ~1 m and make sure Bluetooth is on. The ESP32-C3 uses Apple's standard notification-sharing service (ANCS; iOS decides what it shares) and standard media service (AMS; available when a media app such as Apple Music is active).

### 6.2 Pair and allow notifications

1. On the iPhone open **Settings → Bluetooth**.
2. Under **Other Devices**, tap **MRPS Family Clock** → tap **Pair**. Keep the clock powered and nearby.
   - Serial should show `ble: connected (conn=…)`, then `ble: encryption/pairing established`, then `ble: discovering GATT services on iPhone`.
3. When iOS asks to allow notifications / share system notifications (the wording depends on the iOS version), tap **Allow**. Notification sharing stays under iOS's control; the firmware never bypasses authorization.
4. Wait a few seconds for discovery and subscription:
   ```text
   ble: GATT Service Changed found
   ble: ANCS found (notif=0x.... cp=0x.... data=0x....)
   ble: AMS found (remote=0x.... update=0x.... attr=0x....)
   ble: CCCD tag=0 ok
   ble: CCCD tag=1 ok
   ble: CCCD tag=2 ok
   ble: ANCS subscribed (notif=0x.... cp=0x.... data=0x....)
   ble: CCCD tag=3 ok
   ble: CCCD tag=4 ok
   ble: AMS media info enabled, subscribing to entities
   ble: AMS entity updates subscribed (track/player/queue)
   ble: service discovery complete
   ```
   Exact handles/tags depend on the iPhone. `ble: ANCS service not available` / `AMS service not available` may appear temporarily; GATT Service Changed triggers rediscovery when iOS publishes/changes a service. AMS appears when a media app (e.g. Apple Music) is active. If the user denies notification sharing (or turns off **Share System Notifications** later), no notifications will be delivered even though the clock is connected.

**If pairing fails or no prompt appears:**
- Start with a clean bond: iPhone **Settings → Bluetooth → MRPS Family Clock → Forget This Device**; reset the clock (or erase bonds); toggle iPhone Bluetooth off/on; retry.
- If the clock was reflashed and its stored bond is stale, the firmware replaces the old bond on repeat pairing (`ble: old bond replaced for repeat pairing`).
- If notifications do not show after pairing, check iOS notification settings and (on iOS versions that show it) the accessory's **Share System Notifications** switch.

### 6.3 Test notifications

- Keep the iPhone unlocked and trigger a notification from another device (message, WhatsApp, email, alarm). Serial should log `ble: ANCS added uid=… app=… name=…`, title/subtitle/message, then `ble: display notification -> …`; the LED matrix temporarily shows e.g. `WHATSAPP: <sender> - <message>`, `MESSAGES: …`, `INCOMING CALL: <caller>`, or `IPHONE: …` for system notifications iOS chooses to share.
- The standard ANCS Get App Attributes request resolves the app display name (cached per app), with a built-in mapping fallback. Modified notifications update the text; removed notifications cancel a queued copy and are forgotten so the UID can be used again.
- **Apple's rules still apply:** notifications only arrive if iOS is allowed to share them. If notification previews are hidden, Focus/Do Not Disturb is active, or an app's notifications are off, that content will not arrive; the clock cannot force it. Pre-existing notifications present when connecting are skipped to avoid replaying history.
- **Reconnect test:** turn iPhone Bluetooth off/on or walk out of range and return. Serial should show `ble: disconnected reason=0x…; advertising again shortly`, then `ble: advertising as "MRPS Family Clock"`, then reconnect/encrypt/resubscribe. GATT Service Changed logs `ble: GATT Service Changed indication … -> rediscover` if iOS changes services.
- **Clock-unaffected test:** with the phone away or Bluetooth off, clock face, cloud messages, schedules, birthdays/holidays, weather and OTA continue normally.

### 6.4 Test Now Playing info (Apple Music)

- Open **Apple Music** and play a song. **No allow prompt is needed**; AMS appears automatically and GATT Service Changed may rediscover it if it was not present at connect.
- Serial should show `ble: AMS found …`, `ble: AMS media info enabled …`, `ble: AMS title: …`, `ble: AMS player: Music`, `ble: AMS playback state=1 …`, then `music: screen ON title=<SHORT> time=0:00 dur=… player=Music` and state `MUSIC`.
- The clock is replaced by the Now Playing page: very short song code on the left (e.g. `NAIN` from “Naina”), elapsed time on the right ticking up with clock-style rolling seconds (`0:05` → `0:06`). When the next song starts, the title rolls vertically like the seconds flip; stopping/clearing the queue returns to the clock. Pause freezes elapsed time. Playback buttons are **not** implemented — this is information only.

### 6.5 Display behavior and priority

- **While music is playing**, `STATE_MUSIC` persistently replaces the clock (not an 8 s overlay) and suppresses BLE notifications; it shows the short song code + elapsed time on one page with no scrolling. Manual/cloud family messages can still overlay it briefly.
- **Notifications** use `STATE_BLE`: compact one-page 3×5 text (≤ 8 chars), vertical roll in/out (200 ms), 8 s hold (12 s important/call), 160 ms blank beat, then return to the Now Playing screen or clock. No horizontal ticker.
- Priority: **cloud/manual queue → BLE notification overlay → Now Playing screen / clock → birthday → holiday → weather → status**. Higher-priority BLE items preempt lower-priority BLE or timed scenes; preempted timed scenes repeat on their normal schedule.
- Tunables in `wificlock_c3/ble_companion_config.h`: normal notification 8000 ms, important/call 12000 ms, AMS settle debounce 250 ms, queue/limits 8/8/120.

### 6.6 Tunables (`wificlock_c3/ble_companion_config.h`)

| Constant | Default | Purpose |
|---|---|---|
| `BLE_DEVICE_NAME` | `MRPS Family Clock` | Name shown in iPhone Bluetooth settings |
| `BLE_MEDIA_SHOW_MS` | 8000 ms | Minimum display duration for Now Playing info |
| `BLE_NOTIFICATION_SHOW_MS` | 8000 ms | Minimum display duration for a normal notification |
| `BLE_IMPORTANT_SHOW_MS` | 12000 ms | Minimum display duration for incoming call / important notification |
| `BLE_MEDIA_SETTLE_MS` | 250 ms | Debounce for AMS metadata bursts |
| `BLE_DISPLAY_QUEUE_SIZE` / `BLE_ANCS_PENDING_MAX` / `BLE_TEXT_MAX_LEN` | 8 / 8 / 120 | Queue and text limits |

### 6.7 What is intentionally not included (iOS limits)

- **Music control buttons (play/pause/next/previous)** — Now Playing information is displayed, but no remote commands are sent.
- **Battery percentage and low-battery warnings** — no Allow prompt exists and iPhones normally do not expose battery level; removed, never fabricated.
- **Replies, notification actions, call answer/reject, chat/history access, message previews and OTP parsing** — not included; SMS/iMessage/WhatsApp/mail/chat notifications are ignored entirely for now.
- ANCS content, app availability, notification previews, Focus modes and authorization are controlled by iOS. The firmware only displays what iOS explicitly shares after the user allows it. AMS is available only while a media app is active and some apps may expose less metadata.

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

1. Bump `FIRMWARE_VERSION` in `wificlock_c3/wificlock_c3.ino` (e.g. `2.5.15-cloud` → `2.5.15-cloud`).
2. From `cloud/`:

```bash
FIRMWARE_NOTES="What changed in this release" npm run firmware:release
```

This compiles `wificlock_c3` with the OTA partition scheme, writes `web/public/firmware/wificlock_c3-<version>.bin` + `manifest.json` (version, file, SHA-256, size, notes), builds the PWA and deploys the Worker. Generated `.bin` files are gitignored because they embed the device token.

3. Trigger the update:
   - **Management page → Firmware → Update all clocks**, or
   - family app → **Settings → Advanced mode → Firmware update → Update clock**.

Every clock still on older firmware receives the OTA job on its next sync, downloads the `.bin` from Cloudflare static assets, verifies SHA-256, flashes the inactive 1.9 MB slot and restarts. **Staged rollout:** only one canary clock is offered the update at a time; after it comes back online on the target firmware with a known state, heap ≥ 60,000 and 45 s stable uptime, the next pending clock is offered the update. **Automatic rollback:** a new image must confirm itself after 30 s of WiFi-connected uptime; otherwise the bootloader rolls back at 180 s, the board reports `failed`, and the rollout stops. The group update is marked **done** once all real boards report the new version; offline clocks update automatically when they reconnect.

> **BLE build note:** `2.5.15-cloud` is the current BLE release (pairing + compact notifications + persistent Now Playing screen). OTA slot usage is 1,437,053 bytes (73% of the 1.9 MB slot), global RAM 58,920 bytes (17%). Rollouts are staged one clock at a time and protected by automatic bootloader rollback; USB-recover any board still on the old 2.5.0 boot loop before it can act as canary.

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
| `MRPS Family Clock` not listed in iPhone Bluetooth | Confirm Serial logs `ble: advertising as "MRPS Family Clock"`; advertising includes 128-bit ANCS service solicitation (required by iPhone Settings). Keep phone within ~1 m; toggle Bluetooth; reset clock; flash 2.5.15-cloud |
| iPhone pairing fails / no notification prompt | Forget `MRPS Family Clock` on the iPhone, reset clock, retry; allow notifications and **Share System Notifications** when prompted; check iOS notification settings |
| BLE connected but notifications do not show | Confirm the pairing prompt and **Share System Notifications** are allowed; `ble: ANCS subscribed` must appear in Serial. Only incoming/missed calls show a compact `CALL <name>` page (≤8 chars). All messages and all other app notifications are ignored (Serial: `ble: notification ignored (only calls shown)`), and everything including calls is suppressed while music is playing; history is not replayed |
| Now Playing info does not show | Start playback in Apple Music (or another media app); no allow prompt is needed, but AMS appears only while a media app is active. Check Serial for `ble: AMS media info enabled`, `ble: AMS title: …`, and `music: screen ON …`; wait a few seconds for rediscovery if the app was opened after pairing. Playback buttons are not implemented |
| BLE build reports low heap / cloud sync fails intermittently | BLE + TLS share the C3's limited heap (~60–65 KB free with BLE active). Check `BLE connected=... heap=...` and `cloud ok/fail` in Serial; if a bad image boot-loops, rollback is automatic or reflash 2.5.15-cloud over USB |

---

## 12. More docs

- [`README.md`](README.md) — project overview, architecture, quick start
- [`cloud/README.md`](cloud/README.md) — Worker/D1 API, endpoints, device sync contract, deployment
- [`wificlock_c3/README.md`](wificlock_c3/README.md) — firmware internals, sync behavior, preserved clock logic
- [`TESTING.md`](TESTING.md) — full hardware/cloud/OTA test log
- [`docs/wiring-pinout.svg`](docs/wiring-pinout.svg) — wiring & pinout diagram
