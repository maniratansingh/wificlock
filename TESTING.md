# Testing — v1.0.0-beta

Verified on **28 Dec 2026** with the physical clock and the deployed Cloudflare Worker. **Section 19 (BLE companion `2.5.0-cloud`, 30 Dec 2026) is compile/static-review verified only — physical board + iPhone testing is still pending.**

## Hardware under test

| Item | Detail |
|---|---|
| Board | ESP32-C3 Mini (QFN32 rev v0.4, 4 MB XMC flash, MAC `14:63:93:90:c4:f0`) |
| USB | Native USB-Serial/JTAG (`/dev/cu.usbmodem21201`) |
| Display | 4 × MAX7219 8×8 modules, `FC16_HW`, 32×8 pixels |
| Wiring | GPIO6 → DIN, GPIO4 → CLK, GPIO5 → CS; 5V + common GND |
| Firmware | `2.4.6-cloud` — 1,167,935 bytes flash (59% of the 1.9 MB OTA slot), 47,680 bytes global RAM (14%) |
| Partition scheme | `min_spiffs` — 2 × 1.9 MB OTA app slots (migrated over USB once) |

## Test assets in this repo

- `tests/max7219_test/max7219_test.ino` — standalone display bring-up: all LEDs on/off, each module individually, frame, 4 checkerboard phases, moving bar; prints diagnostics over USB serial.
- `wificlock_c3/` — cloud-sync firmware (device token + Wi-Fi live in gitignored `cloud_secrets.h`).
- `cloud/` — Worker API + D1 migrations + May UI PWA.

## What was verified

### 1. MAX7219 bring-up

- All 4 modules lit correctly through hardware SPI at 8 MHz; patterns cycled with ~10 s period.
- Build: 307,644 bytes flash, 14,572 bytes RAM.

### 2. Cloud app (Playwright/Chromium against the deployed Worker)

- Direct landing on **Family Clock** (no login), no console errors.
- Name modal → save updates the header and localStorage.
- Settings modal → brightness sliders and flip switches save; `configVersion` increments.
- Typing text shows the draft scrolling in the 32×8 canvas preview.
- **Preview → confirm**: opening the review modal does **not** change the server queue; **Keep editing** preserves the draft; **Confirm & send** posts the expected payload.
- Quick statuses (`Tea ready`) and birthday **Wish** open the review modal before sending.
- Holidays modal: filters show **All 52 / Public 27 / Bank 23 / Executive 2**; **Show** previews `TODAY MAKAR SANKRANTI` for 10 s before confirming.
- Tapping an activity row replays it on the LED preview.
- Dark, light and 390 px mobile layouts verified with no horizontal overflow.
- API guards: wrong token → 401 on device sync; queue cap 8; flood guard 20/min; 120-char limit; history trimmed to latest 10 messages (updated in §15); removed auth endpoints return 404.

### 3. Device sync protocol (local Worker + D1 migration test)

- First sync with `configVersion=0`, `calendarVersion=0` returns:
  - config (brightness/orientation/timezone),
  - calendar: 5 birthdays + 52 holidays,
  - `calendarVersion=1`, `pollAfterMs=5000`.
- Second sync with matching versions returns `config=null`, `calendar=null`.
- Calendar includes UP 2027: Makar Sankranti 14 Jan, Republic Day 26 Jan, Holi 23 Mar, Good Friday 26 Mar, Diwali 29 Oct, Christmas 25 Dec, annual bank closing 1 Apr, 2nd/4th Saturday bank closures, etc.

### 4. Live hardware cloud sync (ESP32-C3 flashed over USB)

Serial monitor (115200) after upload:

```text
ESP32-C3 Family Clock 2.1.0-cloud booting...
Connecting to WiFi
Cloud sync ready (poll 5000 ms), free heap 181164
WiFi RSSI -26 dBm  heap 179212
cloud: config applied (day=9 night=5 clockXY=0/1 textXY=0/0)
cloud: calendar applied (5 birthdays, 52 holidays)
cloud: queued command ... (30s): HAPPY BIRTHDAY PAPA
cloud: queued command ... (30s): DINNER IS READY
cloud: queued command ... (30s): STUDY TIME
cloud: sync ok #1  cfg v22  cal v1  heap 168832
cloud: queued command ... (30s): DINNER IS READY
cloud: queued command ... (30s): TEA IS READY
cloud: sync ok #2  cfg v22  cal v1  heap 176264
```

Dashboard/API confirmed:

- device online, firmware `2.1.0-cloud`, RSSI −27 dBm, state `MANUAL`;
- all 5 queued messages pulled in two syncs (max 3 per sync);
- `HAPPY BIRTHDAY PAPA` ACKed `displayed`; the others became `Sending` (delivered) and displayed in turn.

### 5. v2.1.1-cloud hardening (flashed and verified live)

- **Priority queue fix (firmware):** the local queue is now an ordered array; commands with `priority > 0` ("Play next") insert ahead of waiting normal messages instead of always appending to the tail. Verified online after flashing: firmware `2.1.1-cloud`, state `CLOCK`, RSSI −26 dBm, empty queue.
- **Cloud sync failure logging (firmware):** failed syncs now log `cloud: sync failed (#N), will retry` (rate-limited to once per 10 s).
- **D1 write reduction (Worker):** base rows are seeded once per Worker isolate with `INSERT OR IGNORE`; no more family upsert write on every poll/sync.
- **No-op config guard (Worker):** posting the identical config returns `unchanged: true` and does not bump `configVersion` (verified: version stayed at 22).
- **Holiday edge cases (PWA):** the Holidays card no longer shows negative countdowns after the last 2027 public holiday, and the holidays-modal description counts are derived from live data instead of hard-coded.

### 6. OTA update (verified live: 2.2.0-cloud → 2.2.1-cloud)

1. USB-flashed `2.2.0-cloud` once with `PartitionScheme=min_spiffs`; it came online with the new 1.9 MB OTA slot.
2. Built `2.2.1-cloud` with `npm run firmware:build` (static assets: `wificlock_c3-2.2.1-cloud.bin` 1,163,408 bytes, SHA-256 `01120607…6803`, `manifest.json`) and deployed the Worker.
3. Browser test: Settings → **Firmware update** showed `Clock: 2.2.0-cloud`, `Latest: 2.2.1-cloud`, **Update available**. Clicking **Update clock** returned `Update requested — waiting for clock…`, and D1/state showed `otaStatus=requested, otaTarget=2.2.1-cloud`.
4. Device serial:
   ```text
   ota: downloading https://…/firmware/wificlock_c3-2.2.1-cloud.bin
   ota: downloaded 1163408 bytes, sha256 01120607…6803
   ota: verified, rebooting into new firmware
   ESP-ROM:esp32c3-api1-20210207 … rst:0xc (RTC_SW_CPU_RST),boot:0xd (SPI_FAST_FLASH_BOOT)
   ESP32-C3 Family Clock 2.2.1-cloud booting...
   cloud: config applied (day=9 night=5 clockXY=0/1 textXY=0/0)
   cloud: calendar applied (5 birthdays, 52 holidays)
   cloud: sync ok #1  cfg v22  cal v1
   ```
5. Within ~34 s the API/UI showed `firmware=2.2.1-cloud`, `otaStatus=done`, `online=true`, and the Settings modal changed to **Up to date**. No console errors.
6. OTA is explicit: the Worker offers `ota` only after `ota_status='requested'` (set by the UI button), never automatically. Failure is reported once as `otaStatus=failed` and the UI offers **Retry update**.

### 7. Clock seconds fix — 2.2.2-cloud (OTA verified)

- Reported: wrong digit on the seconds display only at :14.
- Change: removed the slide-up seconds transition; seconds digits are now drawn directly each tick (`drawDigit3x5`), and clock redraws happen only when the second changes or every 200 ms. No code path depends on the value 14.
- Published as OTA release **2.2.2-cloud** (1,163,008-byte `.bin`, SHA-256 `b7414093…9c00`, notes in manifest) and installed via `POST /api/family/firmware/update`:
  - serial: `ota: downloading …2.2.2-cloud.bin`, `ota: downloaded 1163008 bytes`, `ota: verified, rebooting into new firmware`, boot banner `2.2.2-cloud`, config/calendar applied, `cloud: sync ok #1`;
  - API after ~34 s: `firmware=2.2.2-cloud, online=true, otaStatus=done`.
- Night dimming: unchanged automatic 20:00–06:00 IST logic; cloud config updated to `brightnessDay=9`, `brightnessNight=1` (was 9/5). Clicking sliders updates the value; no OTA button is involved. Device picks it up on the next 5 s sync.

### 8. MRPS branding + device-token rotation — 2.2.3-cloud (OTA verified)

- **Branding:** MRPS teal palette layered on May UI (`tint #0f9d82`, `primary #0b7a5e` in dark; `#0b7a5e` both in light), header **BY • MRPS**, footer **MRPS · mrps.in**, teal centre dot on the LED mark, MRPS favicon/metadata, package renamed `mrps-family-clock`, docs updated. Playwright checked dark, light and 390 px mobile with no console errors or overflow.
- **Security cleanup:** previously generated OTA `.bin` files were tracked in git and contained the device token. Fix: `web/public/firmware/*.bin` is now gitignored; only `manifest.json` and the build script are tracked. The device token was rotated; the Worker temporarily accepted both tokens (`DEVICE_TOKEN` + `DEVICE_TOKEN_OLD`), **2.2.3-cloud was installed over the air**, the clock reconnected with the new token, then `DEVICE_TOKEN_OLD` was deleted.
- Verified: old token now returns `HTTP 401` on `/api/device/sync`; clock stays **online** on `2.2.3-cloud` with the new token; queue 0; config day 9/15, night 1/15.

### 9. Retro seconds flip restored + daily messages + clean 3-card UI — 2.3.0-cloud

- **Firmware 2.3.0-cloud** (OTA-verified from 2.2.3-cloud in ~30 s, clock online):
  - Retro rolling-seconds animation restored. New `drawSecondsRoll()` renders a single 10-row strip (old digit rows 0–4 over new digit rows 5–9) and draws exactly one source pixel per LED, so old/new digits can never double-draw; unchanged tens stay static; flips are handled after choosing the pixel. Snap (no animation) on NTP jumps.
  - **Daily scheduled messages**: schedules synced via `scheduleVersion`; evaluated on-device in IST, once per matching day, joined to the normal manual queue. Live test: temporary `SCHEDULE TEST` at 18:53 IST — serial showed `cloud: schedules applied (2 daily messages)` then `schedule: fired 18:53 -> SCHEDULE TEST`; deleted afterwards. `GOOD NIGHT` at 22:00 (Every day) remains scheduled.
  - Build: 1,165,529 bytes flash (59%), 46,776 bytes global RAM (14%). OTA `.bin` generated locally (gitignored).
- **Web app**: exactly **3 cards** — live preview (untouched canvas/LED panel), Send a message, full-width Family activity (newest 8 + Show older). Birthdays/Holidays cards and quick-status buttons removed; auto birthday/holiday logic stays on the clock. Desktop hero cards stretch to equal height; no clipped activity scroll box.
- **Advanced mode** (Settings switch, off by default, localStorage): reveals Online badge, sync line, Wi-Fi/Last sync/Firmware metrics, activity duration/priority, and the OTA Firmware update block. Verified toggling on/off; normal view has zero metrics/badges/firmware UI.
- **Daily messages modal**: add (GOOD NIGHT 22:00 Every day), toggle, delete tested in Playwright; `/api/family/schedules` POST/PATCH/DELETE tested live.
- Playwright final pass (dark/light/mobile): 0 console errors, no horizontal overflow.

### 10. Smooth message → clock transition + OTA retry — 2.3.1/2.3.2-cloud

- **Reported bug:** after a scrolling message (e.g. `GOOD MORNING`) finished, the return to the clock looked inconsistent — the message could be cut off at an arbitrary point mid-pass, leaving a visible glitch.
- **Fix 2.3.1-cloud:** `finishStateIfExpired()` is now a clean two-phase exit for every non-clock state: the requested duration is a minimum, the current scroll pass is allowed to complete (so letters are never cut mid-word), the display is cleared for a fixed 160 ms blank beat (`MESSAGE_EXIT_BLANK_MS`), then the clock (or the next queued message) appears. Queued messages therefore transition consistently: finished pass → blank beat → next message. `stateBusy()` keeps all non-clock states busy until that clean exit, so nothing pre-empts a message mid-scroll. Returning to clock clears any in-flight seconds animation so the clock face appears crisp, then the next second rolls normally.
- **Verified live on 2.3.1-cloud:** logged the transition via `/api/family/state` — `MANUAL` `GOOD MORNING` → `CLOCK` `currentText: null` with queue 0 after the pass completed; schedules (`GOOD NIGHT` 22:00 daily) remained synced.
- **OTA reliability (2.3.2-cloud):** during the 2.3.1/2.3.2 deploys, the first OTA request after a static asset deploy occasionally reached the clock without `Content-Length` (`ota: unexpected size -1`, Cloudflare cold-edge response), and the immediate retry succeeded. Firmware now retries the download GET up to 3 times automatically when headers/size are missing (`2.3.2-cloud`, installed OTA and verified: sha256 `068fe98d…`, online, state CLOCK).
- **Build 2.3.2-cloud:** 1,165,903 bytes flash (59%), 46,784 bytes global RAM (14%).

### 11. Repeat-count display logic replaces seconds — 2.4.0-cloud

- **Reported issue:** duration-based messages (15/30/60 s) were unpredictable — short text looped many times inside the timer, while long text could still be cut around the timer boundary and look glitchy. Requested: show a message a chosen number of times (1, 2, 3, 4, 6) and then leave cleanly.
- **Model:** `repeatCount` (1–6) replaces `durationSec` for every custom message and daily schedule. One cycle = one complete scroll pass (or a 2.5 s centered hold for text that fits 32 px). Each cycle is separated by the fixed 160 ms blank beat; after the final repeat's beat, the clock (or next queued message) appears. No pass is ever cut off, regardless of text length.
- **DB:** `migrations/0006_repeat_count.sql` adds `repeat_count` to `commands` and `schedules` and maps legacy rows (`duration_s` ≤20→1, ≤35→2, ≤50→3, ≤70→4, else 6; existing 30s schedule/rows→2). Applied to remote D1. Legacy `duration_s` column/`durationSec` sync field remain as a fallback for pre-2.4 firmware until OTA completes.
- **API/UI:** `POST /api/family/messages` and `/api/family/schedules` accept `repeatCount` (legacy `durationSec` still accepted); state returns `repeatCount`. Compose card has **Repeat 1× / 2× / 3× / 4× / 6×** (default 2×); review dialog says e.g. `3 times`; Daily messages has **Days** + **Times** selectors and rows show `Every day · 2 times`; Advanced activity shows repeat count.
- **Firmware 2.4.0-cloud** (OTA-verified from 2.3.2-cloud): manual queue stores `repeatCount`; scroll pass completion counted in `scrollPassesCompleted`; manual lifecycle uses `manualGapActive` / `manualRepeatsDone`; timed scenes keep their separate pass-completion exit. Serial logs `manual: start 3x "…"` / `manual: finished 3 repeat(s)`.
- **Live timing checks:** `OK` 1× (fits screen) → started then finished in ~2.78 s (2.5 s hold + 160 ms beat); `HELLO FAMILY GOOD MORNING` 2× (25 chars, scrolls) → exactly two full passes in ~14 s, no mid-word cut. Device online on `2.4.0-cloud`, queue 0.
- **Playwright:** 3 cards intact, repeat buttons `['1×','2×','3×','4×','6×']` default 2×; compose review `3 times` + Keep editing retains draft/selection; Daily messages add/toggle/delete temporary `TEMP REPEAT TEST` (Weekends · 3 times) persisted via API and cleaned up; 0 console errors; dark/light/390 px mobile no overflow.
- **Build 2.4.0-cloud:** 1,166,493 bytes flash (59%), 46,800 bytes global RAM (14%). OTA `.bin` gitignored.

### 12. Smooth scrolling fix — 2.4.3-cloud

- **Reported:** `BULLS IN THE MOUNTAINS UK` (4×) sometimes froze mid-scroll — abrupt stops while text was moving, intermittently.
- **Findings (diagnostic builds 2.4.1/2.4.2):**
  - USB Serial (`HWCDC`) writes from the main loop can block up to ~2 s on host backpressure (default 100 ms timeout × 20 retries). All periodic/status/manual logs run in the display loop; `Serial.setTxTimeoutMs(0)` now makes every serial write non-blocking.
  - Each cloud HTTPS sync is a fresh TLS handshake taking ~1.1–2.1 s on the single-core ESP32-C3. The cloud task shared priority 1 with the Arduino loop task, allowing display jitter/starvation. The main loop now runs at priority 2 (`vTaskPrioritySet(nullptr, 2)`); cloud/weather/OTA tasks stay at 1.
  - Scrolling previously re-ran `mx.getChar`/font scans for every visible column on every frame (`textPixelWidth` + `getTextColumnBits` per 40 ms). Messages are now pre-rendered once into a column buffer (`scrollColumns[800]`, `buildScrollColumns`); each animation frame is a constant-time 32-column blit (`drawTextWindow(offsetX)`), with no font lookups while moving.
  - Morning weather fetch was a synchronous HTTPS request in the main loop; it now runs in a background `weatherTask` with results handed back to the main loop.
- **Verification (2.4.2 diagnostic instrumentation):** while `BULLS IN THE MOUNTAINS UK` 4× scrolled with cloud requests of ~1.2 s every 5 s, there were **0 loop gaps > 20 ms** and **0 display frames > 10 ms** over 36 s; total 4-pass scroll ~27.1 s, matching expected timing exactly. Final `2.4.3-cloud` removes the diagnostic logs, was OTA-installed and is online, queue 0.
- **Build 2.4.3-cloud:** 1,167,737 bytes flash (59%), 47,680 bytes global RAM (14%).

### 13. Icon-only sender, preview flip animation, mobile settings — web app

- **Removed:** display name / “Your name” modal / `Save name` button / `Sending as …` chip / default `Family` sender text. Preconfigured message chips were briefly tested and then removed at user request — Send is a clean text box again.
- **Icon-only sender:** header chip is just the selected emoji; tap opens an 8-icon picker (Bull 🐂 default, Elephant 🐘, Lion 🦁, Tiger 🐯, Panda 🐼, Human 🧑, Dog 🐶, Rabbit 🐰) saved in `localStorage["family-clock-icon"]` and sent as `sender`. The Send card also has a subtle inline **Avatar** strip (all 8 icons, one row on mobile) to pick/change avatar while composing; the review dialog shows the chosen avatar badge next to repeat count. Verified: selecting Tiger updates header/localStorage/selected chip and POST payload `sender:"🐯"`; review shows `HELLO | 🐯 | 2 times · Normal queue`. Activity rows show the sender icon only (no member names); legacy history names (`Papa`, `Family`, etc.) map to icons.
- **Live preview flip animation:** `font.ts` now mirrors the firmware’s `drawSecondsRoll()` via `clockFrameColumns()`; `MatrixPreview.tsx` detects second changes and runs the 5-step × 40 ms upward roll, keeping tens static when unchanged and snapping on time jumps. Canvas sampled over 4.3 s showed 5 step frames per second boundary (~40 ms apart), matching the physical clock.
- **Mobile settings fix:** header has an explicit **Settings** button (44 px target); modal CSS fits `100dvh`, respects safe-area insets, and its body scrolls (`overflow-y:auto`, `-webkit-overflow-scrolling:touch`, `touch-action:pan-y`). Playwright at 402×874 touch mobile viewport: Settings opens, modal body scrolls, Advanced toggles and shows Firmware update; no overflow, no console errors.
- **Playwright checks:** header buttons `[🐂, Settings]`; no `Papa/Mummy/Sending as/Save name` text; 0 avatars / 8 sender badges; picking Elephant updates header/localStorage; preview review `GOOD NIGHT | 2 times · Normal queue`; intercepted POST payload `{ text:"GOOD NIGHT", repeatCount:2, urgent:false, sender:"🐘" }`; desktop dark/light and 390 px mobile screenshots refreshed (including `preview/icon-picker.png`).

### 14. Sender chosen at confirmation, optional name, FIFO queue, mobile modal fit

- **Main page cleaned:** removed the inline Avatar strip and header avatar chip entirely; topbar actions = `[Settings]` only. `Play next` toggle removed; `urgent`/priority no longer shown in activity or review.
- **Confirmation dialog:** under **Send as**, 8 avatar buttons (default 🐂) + `Or type your name (optional)` input. Choosing an avatar saves `localStorage["family-clock-icon"]` and clears the name; typing a name deselects avatars and sends that name instead. Review summary shows the chosen avatar badge (or initial for a name) and `2 times · appears in the order sent`.
- **Activity:** emoji/legacy senders show only their icon; custom names typed at confirmation show an initial badge + the name in the meta line.
- **FIFO queue:** Worker `POST /api/family/messages` ignores `urgent`, writes `priority = 0`; device sync commands query orders `created_at ASC` (no priority sort) and sends `priority: 0`, so messages play strictly in the order sent.
- **Mobile browser modal root cause:** `.page-shell` had a transform-based `page-in` animation, which made it the containing block for the fixed modal scrim — scrim height became full page height (1966 px vs 874 px viewport), pushing the settings sheet past the bottom and behind the browser chrome. Changed `page-in` to opacity-only; modal CSS uses `height: 100dvh`, safe-area top/bottom padding, max-height and scrollable body (`touch-action: pan-y`).
- **Verified (Playwright 402×874 touch):** scrim `[0, 874]` height 874; modal `39..827`; after enabling Advanced, modal `10..856` within viewport with body `677/806` scrollable and footer Done visible; no overflow or console errors.
- **Verified confirm flow:** intercept POST payloads — avatar select → `sender:"🐘"`; typing name → `{ text:"HELLO", repeatCount:2, sender:"Rahul" }`; custom activity row rendered `R | Rahul | 20m ago | HELLO FROM RAHUL | Displayed`.
- Screenshots refreshed (old `preview/icon-picker.png` removed).

### 15. Message history retention (latest 10) + OTA 2.4.4-cloud

- **History only:** Family activity / D1 keeps only the latest **10** messages. Older finished messages are deleted; active `queued`/`delivered` messages are never pruned. The UI no longer has **Show older** and renders exactly the 10 rows returned by `/api/family/state`.
- **Worker:** `ACTIVITY_LIMIT = 10`; `buildFamilyState()` query uses `ORDER BY created_at DESC LIMIT 10`; `pruneCommands()` deletes completed rows outside the newest 10 and runs after `POST /api/family/messages` and after device ACK processing. Remote D1 trimmed: `SELECT COUNT(*) FROM commands WHERE device_id='hall-clock'` → **10**.
- **OTA verification:** firmware bumped to **`2.4.4-cloud`** and published through the normal static-asset manifest (`wrangler deploy`), then installed over the air from `2.4.3-cloud` via `POST /api/family/firmware/update`; timeline showed `requested` → after ~40 s device online on `2.4.4-cloud`, `otaStatus: done`, state `CLOCK`, queue 0, activity count 10, config intact (day 6 / night 4). Build stats: 1,167,737 bytes flash / 47,680 bytes RAM (same layout; version bump build).

### 16. Light (default) / dark mode toggle + light accessibility polish + OTA 2.4.5-cloud

- **Theme switcher:** single minimal sun/moon `IconButton` in the top-right corner beside Settings; click toggles instantly with a small pop/rotate animation (`theme-pop` 240ms). Default is **light** even when the OS/browser is in dark mode (`theme` is explicit `'light' | 'dark'`, not `system`). Saved in `localStorage["family-clock-theme"]`; `<html data-may-theme>` and `<meta name="theme-color">` update (`#f2f2f7` light / `#000000` dark); inline script in `index.html` applies the saved theme before first paint to prevent flashing.
- **Light mode contrast polish (reported as washed-out/grey):** May UI's default tertiary label is `rgba(60,60,67,.3)` which was unreadable on white. Added a complete May UI light-theme token override: page `#f2f2f7`, white cards (20px radius, crisp border + soft shadow), primary text `#1c1c1e`, secondary `#3a3a3c`, tertiary labels/timestamps `#636366`, darker success/warning/tint badges (`#18794e` etc.), refined repeat buttons (soft grey / teal-tinted), solid teal enabled Preview button and readable soft-teal disabled state, hairlines between activity rows, white brand mark with orange/teal dots, white theme/settings buttons, and white surface for the LED card. Dark mode untouched. Repository docs/comments refer only to May UI and generic mobile browsers; May UI credited as the design system.
- **Verified (Playwright, OS colorScheme dark):** default `htmlTheme=light`, `rootTheme=light`, page background `rgb(242,242,247)`; toggle aria `Switch to dark mode`; click → `dark`, background `rgb(0,0,0)`, localStorage `dark`, aria `Switch to light mode`; reload keeps dark; click again returns light; no console errors. Mobile 402×874: default light, header `[Switch to dark mode, Settings]`, no overflow. Light screenshots refreshed (`preview/dashboard-light.png`, `preview/dashboard-mobile.png`; `dashboard-mobile-dark.png` added).
- **OTA 2.4.5-cloud:** built/published via `npm run firmware:release` (manifest `2.4.5-cloud`, size 1,167,888 bytes, sha256 `b5670dc4…`); `POST /api/family/firmware/update` → `requested` → device online on `2.4.5-cloud` with `otaStatus: done` in ~51 s; final online `CLOCK`, queue 0, activity 10, config day 5 / night 4. (Theme is a web-app feature deployed to Worker static assets; firmware 2.4.5 is the OTA delivery build.)

### 17. Multi-clock mirroring (2+ boards, ready for 23) — 2.4.6-cloud

- **Why code change was needed:** previously a command was marked `delivered` globally on first sync, so only one board received each message. Now every board identifies itself by MAC (`nodeId` in sync request) and the Worker tracks per-board delivery.
- **DB:** `migrations/0007_multi_clock.sql` adds `clock_nodes` (per-board telemetry: MAC, firmware, RSSI, heap, state, last_seen) and `clock_deliveries` (`command_id`, `node_id`, status, timestamps), applied to remote D1.
- **Worker:** sync upserts `clock_nodes(id=nodeId)`; pending query selects commands created after node registration with no delivery row for that node (`ORDER BY created_at ASC LIMIT 3`), inserts `clock_deliveries`, and ACKs update the node row + global display status. `buildFamilyState` aggregates firmware/online across real MAC nodes (ignores stale `legacy` fallback), returns `clocksTotal`/`clocksOnline`, and Advanced status shows `x/y clocks online`. OTA request is offered to every board below `ota_target`; group status becomes `done` when all real boards report target firmware. New firmware does not replay old history.
- **Firmware 2.4.6-cloud:** adds `doc["nodeId"] = WiFi.macAddress()` to sync request; no other behavior change.
- **Live OTA test:** two physical boards — old MAC `14:63:93:90:c4:f0` and new board MAC `14:63:93:94:0d:f0` — both running 2.4.5 were updated to `2.4.6-cloud` from one `POST /api/family/firmware/update` request; after ~40 s state showed `firmware: 2.4.6-cloud`, `clocksOnline: 2`, `clocksTotal: 2`, `otaStatus: done`; `clock_nodes` had both MAC rows at 2.4.6 (legacy row removed).
- **Broadcast test:** sent `ALL CLOCKS SYNCED` (1×). Both boards received and ACKed it: `clock_deliveries` had two rows for the command — `14:63:93:90:c4:f0 displayed` and `14:63:93:94:0d:f0 displayed`; global status `displayed`; test command/delivery rows cleaned afterward. Both boards continue syncing distinct telemetry (`clocksOnline 2/2`).
- **Adding more clocks:** flash the same 2.4.6-cloud firmware + `cloud_secrets.h` over USB (`esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs`); each board auto-registers its MAC and mirrors all future messages/config/schedules/OTA — no per-device cloud code change needed.

### 18. Both clocks online check + password-protected management page

- **Both clocks verified online:** `GET /api/family/state` → `firmware: 2.4.6-cloud`, `clocksOnline: 2`, `clocksTotal: 2`, `otaStatus: done`, queue 0, activity 9. `clock_nodes` rows: `14:63:93:90:c4:f0` (RSSI −36 dBm) and `14:63:93:94:0d:f0` (RSSI −37 dBm), both `CLOCK`, both on `2.4.6-cloud`.
- **Management page `/manage`:** new `Management.tsx`, password gate (password set as Worker secret `ADMIN_PASSWORD`, never stored in repo/D1; sent as `X-Admin-Password`, kept in `sessionStorage` per tab and cleared by Lock). New Worker routes `GET /api/admin/state` and `POST /api/admin/firmware/update` return 401 for missing/wrong password, 200/JSON for the correct password.
- **Management UI:** Clocks summary (`2 / 2 online` + online/offline/registered pills), Firmware card (latest `2.4.6-cloud`, `On latest 2/2`, notes, Update-all button disabled as `All clocks up to date`), All clocks list (MAC, online + checked-ago, Wi-Fi dBm, uptime, state, firmware badge, Update pending badge when behind). Refresh/Lock/Clock buttons, 5s auto-refresh, light/dark toggle shared with main app, mobile layout (402×874 no overflow). Playwright: wrong password shows `Wrong password. Try again.`; correct password unlocks; rows `14:63:93:94:0d:f0` and `14:63:93:90:c4:f0` shown with `2.4.6-cloud`; admin update endpoint returns `alreadyUpToDate: true` when all clocks are current.
- **Screenshots:** `preview/management.png`, `preview/management-login.png`.

### 19. BLE companion — 2.5.0-cloud (pairing + notifications + Now Playing info; compile/static verified, iPhone + board testing pending)

**Scope implemented:**
- **Pair / Connect allow:** advertise as `MRPS Family Clock`; connect → security pairing; bonding stored in NVS; repeat-pairing bond replacement; encrypted reconnect; advertising resumes after disconnect/failure.
- **Share Notifications allow (ANCS):** discover GATT Service Changed + ANCS; subscribe Data Source before Notification Source; request App Identifier, Title, Subtitle, Message, MessageSize, Date, positive/negative action labels; resolve app display name via standard Get App Attributes with cache/fallback; assemble fragmented Data Source responses; handle Added/Modified/Removed; dedupe by UID; skip pre-existing history; suppress silent notifications from display; format incoming calls, WhatsApp/messages, email and generic apps.
- **Now Playing music information (AMS, no Allow prompt required):** discover AMS; enable Remote Command notifications; wait 500 ms; enable Entity Update; subscribe Track/Player/Queue attributes; parse title, artist, album, player/app name (Apple Music reports `Music`), playback state (PLAYING/PAUSED/REWINDING/FAST FORWARDING/STOPPED), duration and elapsed position; refetch truncated Entity Attribute values; debounce metadata bursts; display large seeks but do not re-interrupt the clock on normal elapsed ticks. Apple Music supplies full Now Playing metadata as Apple's own default player; third-party apps may expose less.
- **Display:** `STATE_BLE` overlay using the existing scroll/pass-completion engine; active cloud/manual/scheduled messages finish first; priority incoming call/important (12 s) > normal notification (8 s) > Now Playing media (8 s) > timed scenes; 160 ms blank beat before clock/next item.
- **Deliberately not implemented:** music control buttons/remote commands, Battery Service/percentage/low-battery detection, BOOT button gestures, notification replies/actions, call answer/reject, chat/history access, OTP-specific parsing. Battery and button features built earlier were removed; Now Playing information was restored because iOS provides it through the standard media service without any Allow prompt.

**Build verified (30 Dec 2026):**

```text
FQBN: esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs
core: esp32:esp32 3.3.12 (ESP-IDF 5.5.x, NimBLE), MD_MAX72XX 3.5.1, ArduinoJson 7.4.3
Result: Sketch uses 1429637 bytes (72%) of program storage space. Maximum is 1966080 bytes.
        Global variables use 58600 bytes (17%) of dynamic memory, leaving 269080 bytes for local variables. Maximum is 327680 bytes.
```

- Compiles cleanly with the existing `cloud_secrets.h`; `npm run typecheck` and `npm run build` pass. No Worker API, D1, migration or web app code changes.
- Local OTA assets generated with `npm run firmware:build` (not deployed): `cloud/web/public/firmware/wificlock_c3-2.5.0-cloud.bin` 1,429,792 bytes, SHA-256 `c4b6c52f526b1123fed032da2a64b89fd28a08df46a2f42a120f27fe0c43a2e6`; `manifest.json` updated to `2.5.0-cloud`. No OTA release was pushed to production clocks.
- Protocol UUIDs/command/response formats were checked against Apple's ANCS/AMS references and Espressif's official NimBLE ANCS + BLE AMS examples; NimBLE APIs/lib linkage verified by the successful link.
- Code review included: GATT-client single-procedure serialization token, deferred rediscovery while an ATT op is in flight, disconnect/connect cleanup ordering, ANCS Data Source-before-Notification Source subscription, AMS 500 ms Entity Update CCCD delay, long-write fallback for app attributes, notification UID dedupe/tag cancellation, elapsed-tick non-interruption, cloud/manual finish-before-BLE rule, and removal of non-Allow-gated features (battery/buttons/replies).

**NOT yet verified (requires physical ESP32-C3 + iPhone):**

- [ ] Boot with WiFi + BLE coexistence; free heap during WiFi/TLS/cloud sync and OTA with BLE active; no watchdog/loop-stall regressions.
- [ ] iPhone Bluetooth pairing prompt, bonding persistence in NVS across power cycles, automatic encrypted reconnect with no second pairing prompt, repeat-pairing after reflash.
- [ ] Notification-sharing allow prompt / **Share System Notifications** toggle; denial behavior; real delivery for WhatsApp, Messages, Mail, incoming/missed calls and other apps; clock only displays what iOS shares (previews/Focus/per-app settings apply).
- [ ] App DisplayName resolution (`Get App Attributes`), title/message/action/date payloads, fragmented Data Source responses at the negotiated MTU, pre-existing history skipping, modified/removed events, UID dedupe.
- [ ] Apple Music Now Playing: AMS presence/absence (GATT Service Changed), title/artist/album/player/duration, PLAYING/PAUSED/STOPPED states, elapsed position/seek refresh, truncated Entity Attribute reads, queue state; verify ordinary elapsed ticks do not re-interrupt the clock.
- [ ] LED display behavior on real 32×8 output: call/important above notification above media, preemption of timed scenes, clean scroll-pass exit + 160 ms blank beat, cloud/manual message protection, readability/durations.
- [ ] GATT Service Changed rediscovery, disconnect/reconnect advertising resume, 60 s security timeout, failed-encryption termination, device listing name on iOS.
- [ ] OTA delivery of the ~1.43 MB BLE build (not deployed as part of this change; manifest generated locally only).

**How to run the pending test:** follow `SETUP.md` §6 step by step with Serial at 115200; record the serial log and observed LED messages for each checkbox, then append results here. Do **not** publish this build over OTA to production clocks until the pending checks pass.

## Reproduce

```bash
# cloud
cd cloud
npm install
npm run typecheck
npm run build
npx wrangler deploy

# firmware (after creating cloud_secrets.h from cloud_secrets.example.h)
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" wificlock_c3
arduino-cli upload  --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs" -p /dev/cu.usbmodemXXXX wificlock_c3

# display bring-up
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc" tests/max7219_test
```

## Known limits in v1.0.0-beta

- No in-app authentication; put the deployment behind Cloudflare Access before sharing the URL. (Only free Cloudflare products are used — no card.)
- OTA requires the `min_spiffs` partition scheme (one-time USB flash from the old 1.2 MB layout) and an explicit click on **Update clock**. Automatic bootloader rollback is not enforced; failed downloads hashes are rejected before switching slots and are reported for retry.
- Birthdays are seeded in D1 (no app UI to add/edit them yet); holidays are the 2027 UP list.
- Local weather fetch still uses `setInsecure()` and runs in the main loop only between 06:00–12:00 IST.
- **BLE companion `2.5.0-cloud`:** pairing + notification sharing + Now Playing music information, compile-verified only. iPhone pairing/notification authorization/real notification delivery, Apple Music Now Playing metadata, reconnect/Service Changed and WiFi+BLE heap behavior on a physical board are untested. Music control buttons, battery, BOOT button actions, replies, actions and OTP-specific parsing are intentionally absent. Apple controls notification previews, Focus/per-app settings and sharing; pre-existing notifications are skipped; music info appears only while a media app is active; active cloud/manual/scheduled messages finish before any BLE overlay.
