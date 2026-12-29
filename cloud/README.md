# Family Clock · MRPS — cloud + web app

The IoT control plane for the ESP32-C3 MAX7219 wall clock, branded for **[MRPS — Mani Ratan Singh](https://mrps.in)**. It is deliberately tiny and runs on **Cloudflare's free plan with no card required**:

- **One Worker** (`singh-family-clock`) serves both the PWA and `/api/*` from the same origin.
- **One D1 database** (`singh-family-clock-db`) holds family, members, device, config, birthdays, commands and activity.
- **Static assets** serve the PWA and OTA firmware files (`/firmware/manifest.json` + versioned `.bin`) — no R2, no KV, no Durable Objects, no paid features.

UI comes from the **May UI** design system (`@adit_firdaus/may-ui`, the published package from the private `may-ui` repo), with a custom 32×8 LED matrix preview drawn on canvas.

> **Full setup guide:** see **[../SETUP.md](../SETUP.md)** for hardware wiring/pinout, deploying the Worker + D1, configuring secrets, flashing clocks, adding multiple boards, `/manage` password setup and OTA releases.

## Screenshots

| | |
|---|---|
| ![Dashboard](preview/dashboard-dark.png) | ![Review and confirm](preview/review-confirm.png) |
| ![Daily messages](preview/daily-messages.png) | ![Mobile](preview/dashboard-mobile.png) |

Also in `preview/`: `dashboard-light.png` (default), `dashboard-dark.png`, `dashboard-mobile.png` (light), `dashboard-mobile-dark.png`, `settings.png`, `daily-messages.png`, `review-confirm.png`, `management.png`, `management-login.png`. The header is **Family Clock** with a small **BY MRPS** byline; the footer carries **MRPS · mrps.in**. MRPS teal replaces the default May UI blue for tint/primary buttons, sliders and links (darker teal in light mode for contrast), while the LED preview keeps its warm red-orange glow.

**Theme:** light mode is the default (even when the device is in dark mode) and dark mode keeps the deep-black look. A single minimal sun/moon icon in the top-right corner toggles instantly with a small pop animation; the choice persists in `localStorage["family-clock-theme"]`. Light mode uses a May UI grouped white palette: page `#f2f2f7`, white cards with a crisp border/soft shadow and 20px radius, deep charcoal text `#1c1c1e`, secondary `#3a3a3c`, readable tertiary timestamps/hints `#636366`, darker success/warning/tint badges, refined teal controls and a white app mark with orange/teal dots.

The default dashboard is deliberately just **three consistent elements** — a two-column hero row (live preview + send message) and a full-width family activity card below. Birthdays/holidays are automatic on the clock and are no longer shown as dashboard cards; quick-status buttons were removed to cut clutter.

## Authentication model

**There is no login inside the app.** The dashboard opens straight onto the family clock. Authentication is intended to live at the edge (Cloudflare Access / Zero Trust) once enabled, exactly like the private `family-hub` setup.

- The main page has **no avatar or name controls** — sender identity is chosen in the **Send this message?** confirmation dialog under **Send as**: pick one of 8 avatar icons (🐂 bull default, 🐘 elephant, 🦁 lion, 🐯 tiger, 🐼 panda, 🧑 human, 🐶 dog, 🐰 rabbit — remembered in `localStorage["family-clock-icon"]`), or type a name instead (optional; overrides the avatar for that send). Activity shows the avatar icon, or the custom name if one was typed; legacy history names (`Papa`, `Family`, etc.) map to icons automatically.
- The device sync endpoint still authenticates the ESP32-C3 with a separate Bearer `DEVICE_TOKEN` (never exposed to the browser).
- **Management page `/manage`** is protected by a password header (`X-Admin-Password`) checked against the Worker secret `ADMIN_PASSWORD` (never committed); the password is kept in `sessionStorage` per tab and cleared by Lock. Endpoints: `GET /api/admin/state`, `POST /api/admin/firmware/update`.
- **Until Cloudflare Access is enabled, anyone who knows the URL can view/queue messages.** That is acceptable for a LED clock with no personal or financial data, and the API has guard rails: 8 active messages max, 20 messages/minute, 120 characters, and only the latest **10** messages kept in history (older finished rows are pruned automatically). Put it behind Access before sharing the URL.

## What it does today

- **1 · Live 32×8 LED preview** on canvas: clock face with HH:MM:SS and the same retro upward rolling-seconds flip as the physical clock (5 steps × 40 ms, tens static when unchanged, snap on jump), draft text while you type, scrolling queued/active messages, and tap any activity row to replay it.
- **2 · Send a message** (repeat **1× / 2× / 3× / 4× / 6×**) with live preview while typing. Each repeat is one complete scroll pass (or a 2.5 s hold if the text fits on the 32×8 screen), separated by a fixed 160 ms blank beat; a message is never cut off mid-letter, however long the text. **Preview, then confirm:** `Preview & send` opens a review dialog with the scrolling LED preview, exact text, repeat count, and **Send as** (8 avatars or optional name) (`Confirm & send` / `Keep editing`). Nothing is queued until you confirm. There is no Play next button — messages display strictly in the order they are sent (FIFO).
- **Daily messages (custom scheduled texts):** the **Schedule** button in the Send card opens a modal to add texts like `GOOD MORNING` at 7:00 AM or `GOOD NIGHT` at 10:00 PM, repeating Every day / Weekdays / Weekends, with its own repeat count (1×–6×). Up to 12 daily messages; each can be toggled or deleted. They are synced to the clock and evaluated **on-device in IST**, so they still fire if the cloud is briefly offline.
- **3 · Family activity** with delivery states `Queued → Sending → Displayed` / `Failed`, showing only the **latest 10 messages** (no Show older / infinite pile-up); older completed rows are deleted from D1 automatically (active queued/delivered rows are never pruned). Normal mode hides repeat count, Advanced mode shows it.
- **Light (default) / dark mode toggle:** single minimal sun/moon icon top-right with pop animation; respects explicit user choice (default light), persists in localStorage, and sets `data-may-theme` on `<html>` (with an inline pre-paint script to avoid flashing the wrong theme). Light-mode contrast overrides make all labels/hints/placeholders/badges readable.
- **Automatic birthdays & holidays stay on the clock:** the 5 family birthdays and UP 2027 holiday calendar (27 public/gazetted, 2 executive-order, 23 bank-only) are still synced for the firmware's automatic `HAPPY BIRTHDAY <NAME>` / `TODAY <HOLIDAY>` logic, but their dashboard cards and quick-status buttons were removed for a cleaner UI.
- **Clock settings:** visible **Settings** button in the header opens a scrollable, safe-area-aware May UI modal with Day/Night brightness (0–15), live IST auto-mode note (06:00–20:00 day, 20:00–06:00 night), clock/text flip switches, and **Advanced mode**.
- **Advanced mode (off by default, saved in localStorage):** only then do technical widgets appear — Online badge, sync status line, Wi-Fi RSSI / Last sync / Firmware metrics, activity repeat count, and the **Firmware update** OTA section inside Settings. Regular users never see those controls.
- **OTA firmware update** (Advanced mode → Settings): current vs latest version, notes, **Update clock**; Worker offers `ota` only after the click; progress tracked in D1; device downloads, verifies SHA-256, restarts, and confirms health (automatic bootloader rollback if it fails). Rollouts are staged one clock at a time: only the canary board is offered the update until it reports the target version with a healthy state, heap ≥ 60,000 and ≥ 45 s uptime.
- **Multi-clock mirroring (2.4.6+):** every ESP32-C3 board sends its MAC as `nodeId` and registers in `clock_nodes`. Messages are broadcast to all boards (each gets its own `clock_deliveries` row and ACK, oldest first); config, calendar, daily schedules and OTA apply to every clock. Advanced mode status line shows `x/y clocks online`. Adding a new clock = flash the same firmware + secrets; no per-device code change.
- **Management page (`/manage`):** password gate + minimal dashboard: online/total clocks summary, list of every board (MAC, online/offline + last check-in, firmware, Wi-Fi RSSI, uptime, state, update-pending badge), firmware card with latest version/notes/on-latest count and **Update all clocks** button (disabled when all up to date, shows requested/failed states), Refresh, Lock, light/dark toggle, Clock back link. Auto-refreshes every 5s and follows the same May UI light/dark theme.
- **Device sync API** for the ESP32-C3 (5 s polling, per-board `nodeId`): broadcast commands, per-board ACKs, config, calendar, daily-message schedules, staged OTA handoff (single canary via `ota_canary`) and rollback failure reports (`otaStatus: failed`).

Text is sanitised to the clock's alphabet (A–Z, 0–9, space, `- . : / ( )`) and uppercased, mirroring the firmware.

## Layout

```text
cloud/
├── wrangler.jsonc          Worker + static assets + D1 binding
├── migrations/
│   ├── 0001_init.sql       families, members, devices, configs, commands
│   ├── 0002_birthdays.sql  birthdays + five seeded family birthdays
│   ├── 0003_holidays_2027.sql  UP 2027 calendar (52 entries)
│   ├── 0004_ota.sql        ota_status / ota_target columns on devices
│   ├── 0005_schedules.sql  daily scheduled messages
│   ├── 0006_repeat_count.sql  repeat_count on commands + schedules (maps legacy seconds)
│   └── 0007_multi_clock.sql   clock_nodes (per-MAC telemetry) + clock_deliveries (broadcast ACKs)
├── scripts/build-firmware.mjs  compiles firmware + writes public/firmware manifest/bin
├── src/index.ts            Hono API (state, messages, config, device sync, OTA)
├── web/                    React 19 PWA using May UI
│   ├── index.html
│   ├── public/favicon.svg
│   └── src/{App.tsx,Management.tsx,MatrixPreview.tsx,font.ts,styles.css,main.tsx}
├── preview/                captured screenshots
└── .dev.vars               local DEVICE_TOKEN (gitignored)
```

## No-card guarantee

Only these Cloudflare resources are used:

| Resource | Plan | Card needed |
|---|---|---|
| Workers + Static Assets | Free | No |
| D1 | Free | No |

No R2, Workers Paid, Images, Stream, Queues, Durable Objects, Load Balancing, custom domain, or Cloudflare Access is configured by this repo. If a free quota is exhausted, Cloudflare throttles the free service — it does not bill. No billing profile or payment method was added.

## API

| Method | Path | Auth | Purpose |
|---|---|---|---|
| `GET` | `/api/health` | none | Liveness |
| `GET` | `/api/family/state` | none (edge gate later) | Device, config, members, activity, daily schedules, firmware info |
| `POST` | `/api/family/messages` | none (edge gate later) | `{ text, repeatCount, sender }` → queues a message FIFO (legacy `durationSec` accepted; `urgent` ignored) |
| `POST` | `/api/family/config` | none (edge gate later) | Partial config update → bumps `configVersion` (no-op if unchanged) |
| `POST` | `/api/family/schedules` | none (edge gate later) | `{ text, hour, minute, daysMask, repeatCount }` → add daily message (max 12) |
| `PATCH` | `/api/family/schedules/:id` | none (edge gate later) | `{ enabled }` → toggle a daily message |
| `DELETE` | `/api/family/schedules/:id` | none (edge gate later) | Delete a daily message |
| `POST` | `/api/family/firmware/update` | none (edge gate later) | Sets `ota_status='requested'` for the latest static firmware manifest |
| `GET` | `/api/admin/state` | `X-Admin-Password` | Management status: all clocks, summary counts, firmware/OTA status |
| `POST` | `/api/admin/firmware/update` | `X-Admin-Password` | Request OTA update for every clock below latest firmware |
| `POST` | `/api/device/sync` | Bearer `DEVICE_TOKEN` | Per-board telemetry (`nodeId`), broadcast commands, ACKs, config, calendar, schedules, OTA handoff |

### Device sync

`POST /api/device/sync` with `Authorization: Bearer <DEVICE_TOKEN>`:

```json
// request
{
  "fw": "2.4.6-cloud",
  "nodeId": "14:63:93:90:c4:f0",
  "rssi": -29,
  "heap": 182000,
  "uptime": 512,
  "state": "CLOCK",
  "currentText": "",
  "configVersion": 7,
  "calendarVersion": 0,
  "scheduleVersion": 0,
  "otaStatus": "failed",
  "otaTarget": "2.2.1-cloud",
  "acks": [{ "id": "cmd_ab12cd34", "status": "displayed" }]
}

// response
{
  "serverTime": 1798450000000,
  "configVersion": 7,
  "config": null,
  "calendarVersion": 1,
  "calendar": {
    "birthdays": [{ "name": "Papa", "day": 24, "month": 4 }],
    "holidays": [{ "year": 2027, "month": 1, "day": 14, "title": "Makar Sankranti", "category": "public" }]
  },
  "commands": [
    { "id": "cmd_ef56gh78", "type": "show_message", "text": "DINNER IS READY", "repeatCount": 2, "durationSec": 30, "priority": 0 }
  ],
  "ota": {
    "version": "2.2.1-cloud",
    "url": "https://<worker>/firmware/wificlock_c3-2.2.1-cloud.bin",
    "sha256": "<64 hex>",
    "size": 1163408,
    "notes": "…"
  },
  "pollAfterMs": 5000
}
```

- `config` is `null` unless the device's `configVersion` is behind.
- `calendar` (birthdays + the 52 UP 2027 holidays) is `null` unless the device's `calendarVersion` is behind; it is sent once and cached on the clock.
- `scheduleVersion` (max `updated_at` of the schedule rows) and `schedules` (enabled daily messages) are included; `schedules` is an array only when the clock's `scheduleVersion` is behind, otherwise `null`. Each schedule carries `{ id, text, hour, minute, daysMask, repeatCount, durationSec }` (bit 0 = Sunday … bit 6 = Saturday; `durationSec` is the legacy seconds fallback for pre-2.4 firmware during OTA).
- Commands are broadcast: each board (`nodeId`) gets every command once, oldest first (`created_at ASC`, `priority: 0`), tracked in `clock_deliveries`; each board ACKs its own delivery on the next sync. New boards only receive commands created after they first register (no old-history replay).
- `ota` is `null` unless the family clicked **Update clock** (`ota_status='requested'`), the device is behind the static `/firmware/manifest.json` version, and it is not already on that version. Device-reported `otaStatus` (`downloading`, `verifying`, `rebooting`, `failed`, `done`) and `otaTarget` are stored on the device row.
- Device is online when it synced within the last 45 seconds.

### OTA release pipeline (no R2)

- `cloud/scripts/build-firmware.mjs` compiles `wificlock_c3` with `PartitionScheme=min_spiffs` and publishes:
  - `web/public/firmware/wificlock_c3-<version>.bin`
  - `web/public/firmware/manifest.json` (`version`, `file`, `sha256`, `size`, `builtAt`, `notes`)
- `FIRMWARE_NOTES="…" npm run firmware:release` = firmware build + Vite build + `wrangler deploy`. Vite copies `web/public/firmware/` into `dist/firmware/`, which Cloudflare serves as static assets (free).
- **Generated `.bin` files are gitignored** (`web/public/firmware/*.bin`): the firmware embeds the device token, so binaries must be built locally (or in private CI) and never committed. Only `manifest.json` and the build script live in git. Rotate via `wrangler secret put DEVICE_TOKEN` + rebuild/re-OTA if a binary leaks; during rotation the Worker can temporarily accept `DEVICE_TOKEN_OLD` until the clock updates.
- The Worker reads `/firmware/manifest.json` through the `ASSETS` binding (cached per isolate).
- `migrations/0004_ota.sql` adds `ota_status` and `ota_target` to `devices`.
- Device flashes only after explicit user approval; failure is reported once and the UI shows **Retry update**. With multiple clocks, `ota_status='requested'` + `ota_target` is served to every board below that firmware; the group status becomes `done` once all real boards report the target version.

### Old clock logic in the cloud-sync firmware

The ESP32-C3 `2.2.2-cloud` firmware keeps the original display behaviour:

1. **Manual / cloud messages first** — queue is strictly FIFO (oldest sent plays first; no Play next / priority jumps).
2. **Birthdays first**: on a matching date, `HAPPY BIRTHDAY <NAME>` scrolls for 12 s and repeats every 60 s while idle.
3. **Holidays next**: on a matching holiday date (and not a birthday), `TODAY <HOLIDAY TITLE>` scrolls for 10 s and repeats every 30 s while idle.
4. **Morning weather** (06:00–12:00 IST) is skipped on birthdays, as before.
5. **Status scenes** (`NO WIFI`, `SYNCING TIME`) cover connectivity/sync gaps, and the clock face is the idle fallback.
6. Config values map 1:1 to the existing sketch: brightness 0–15, `clockFlipX/Y`, `textFlipX/Y`; holidays/birthdays come from the synced calendar instead of hard-coded arrays.

## Configuration

Three values exist now:

- `FAMILY_NAME` — plain var in `wrangler.jsonc` (`Family Clock`; not shown as a surname/title in the UI).
- `DEVICE_TOKEN` — Worker secret, 48 hex chars; also kept in `.dev.vars` for local dev. Generate with `openssl rand -hex 24`.
- `ADMIN_PASSWORD` — Worker secret for the `/manage` password gate; kept out of the repo and configurable from the management UI (sent only in the `X-Admin-Password` request header over HTTPS).

```bash
npx wrangler secret put DEVICE_TOKEN
npx wrangler secret put ADMIN_PASSWORD
```

The old `FAMILY_CODE` and `SESSION_SECRET` secrets were deleted from the Worker.

## Develop / deploy

```bash
cd cloud
npm install

# local
npm run build
npm run db:migrate:local
npm run dev:api          # Worker on :8787 (uses .dev.vars)
npm run dev:web          # Vite on :5173, proxies /api → :8787

# production
npm run build
npm run db:migrate:remote
npx wrangler deploy
```

## Test / simulate the clock

```bash
# queue a message (no login needed)
curl -H 'Content-Type: application/json' \
  -d '{"text":"DINNER IS READY","repeatCount":2,"sender":"🐂"}' \
  https://<worker-url>/api/family/messages

# simulate the clock syncing
curl -H "Authorization: Bearer <DEVICE_TOKEN>" -H 'Content-Type: application/json' \
  -d '{"fw":"2.0.0","rssi":-29,"heap":180000,"uptime":120,"state":"CLOCK","configVersion":0}' \
  https://<worker-url>/api/device/sync
```

## Tested end-to-end

With Playwright (Chromium) against the deployed Worker:

- direct no-auth landing → **Family Clock / BY MRPS** header; MRPS · mrps.in footer; no console errors;
- exactly **3 cards** (`cards: 3`): Hall Clock (live preview), Send a message, Family activity; no Birthdays card, no Holidays card, no quick-status buttons;
- normal mode: no Online badge, no status line, no metrics row; Settings shows only brightness/auto-brightness note + flip switches + **Advanced mode** switch (off by default);
- toggling **Advanced mode** reveals the Online badge, Wi-Fi / Last sync / Firmware metrics on the dashboard and the **Firmware update** OTA block in Settings; turning it off hides them again;
- typing shows the draft in the LED preview; **Preview & send** opens the review modal; **Keep editing** keeps the draft;
- **Daily messages** modal: added `GOOD NIGHT` at 22:00 (Every day) and repeat 2×, added a temporary weekend message at 3× and deleted it, toggled it off/on, list updated correctly;
- live schedule firing: temporary `SCHEDULE TEST` at 18:53 IST synced and fired on the device at exactly 18:53, then deleted; repeat-count test `OK` 1× finished in ~2.8 s (2.5 s hold + 160 ms beat) and a 25-char scrolling message 2× completed exactly two full passes (~14 s) with no cut-off;
- migration `0006_repeat_count.sql` applied to remote D1; legacy rows mapped (`30s` → 2×, `60s` → 4×); old firmware 2.3.2 remained compatible via legacy `durationSec` until OTA to 2.4.0;
- activity history cap: D1 trimmed to the latest 10 messages; Worker `pruneCommands()` runs on new sends and ACKs (protecting queued/delivered); `/api/family/state` returns at most 10; UI has no Show older button; verified 10 rows returned;
- scrolling smoothness (`2.4.3-cloud`): pre-rendered column buffer, display loop priority 2 above TLS tasks, non-blocking USB serial, background weather fetch — diagnostic run of `BULLS IN THE MOUNTAINS UK` 4× showed 0 loop gaps >20 ms and 0 frames >10 ms while cloud requests took ~1.2 s each;
- icon-only sender + live preview animation: main page has **no** avatar/name controls and **no Play next**; header is `[Settings]`; the confirmation dialog has 8 **Send as** avatars (default 🐂) plus optional name input — selecting 🐘 updates the review badge, typing `Rahul` clears the avatar selection and POSTs `sender:"Rahul"` (custom activity row shows initial badge `R` + name `Rahul`; emoji senders show icon only); preview canvas sampled 4.3 s showed 5 roll-step frames per second boundary (~40 ms each);
- messages are strictly FIFO per board: Worker ignores `urgent`, writes `priority = 0`, and hands out commands by `created_at ASC`; Play next toggle removed from UI;
- multi-clock mirroring (`2.4.6-cloud`): two physical boards (MACs `14:63:93:90:c4:f0`, `14:63:93:94:0d:f0`) both OTA-updated from a single request and both ACKed the same `ALL CLOCKS SYNCED` message (`clock_deliveries` 2 displayed rows); `clocksOnline 2/2`; new boards only need the same firmware flashed;
- mobile modal geometry verified at 402×874 touch: scrim is exactly viewport height 874 (fixed the page-shell transform containing-block bug), modal fits `39..827` (with Advanced expanded `10..856`, body scrolls 677/806), visible **Settings** button, no overflow or console errors;
- light (default) / dark theme toggle: fresh context with OS dark still defaults to light; sun icon → click → moon icon + `data-may-theme="dark"` + body `rgb(0,0,0)` + localStorage `dark`; reload persists dark; click again returns light (`rgb(242,242,247)` background); no console errors; mobile 402×874 header buttons `[Switch to dark mode, Settings]`, no overflow;
- management page `/manage`: no/wrong password → 401; correct password unlocks; shows `2 / 2 online`, both MACs with `2.4.6-cloud`, `All clocks up to date` disabled button; admin update endpoint returns `alreadyUpToDate: true`; mobile 402×874 no overflow;
- light-mode accessibility: computed text colors `#0f172a` / `#3b4a5c` / `#5a6878`; tertiary hint/time/footer contrast **5.7:1** on white; success badge `#16703a`; soft teal disabled Preview button with readable teal label; screenshots refreshed (`dashboard-light.png`, `dashboard-mobile.png`, `dashboard-mobile-dark.png`);
- dark, light and 390 px mobile layouts: no console errors, no horizontal overflow; desktop hero cards stretch to equal height and Family activity spans full width.
