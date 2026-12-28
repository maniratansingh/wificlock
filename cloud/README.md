# Family Clock · MRPS — cloud + web app

The IoT control plane for the ESP32-C3 MAX7219 wall clock, branded for **[MRPS — Mani Ratan Singh](https://mrps.in)**. It is deliberately tiny and runs on **Cloudflare's free plan with no card required**:

- **One Worker** (`singh-family-clock`) serves both the PWA and `/api/*` from the same origin.
- **One D1 database** (`singh-family-clock-db`) holds family, members, device, config, birthdays, commands and activity.
- **Static assets** serve the PWA and OTA firmware files (`/firmware/manifest.json` + versioned `.bin`) — no R2, no KV, no Durable Objects, no paid features.

UI comes from the **May UI** design system (`@adit_firdaus/may-ui`, the published package from the private `may-ui` repo), with a custom 32×8 LED matrix preview drawn on canvas.

## Screenshots

| | |
|---|---|
| ![Dashboard](preview/dashboard-dark.png) | ![Review and confirm](preview/review-confirm.png) |
| ![Holidays 2027](preview/holidays-2027.png) | ![Mobile](preview/dashboard-mobile.png) |

Also in `preview/`: `dashboard-light.png`, `settings.png`, `ota-update.png`, `ota-up-to-date.png`. The header is **Family Clock** with a small **BY MRPS** byline; the footer carries **MRPS · mrps.in**. MRPS teal replaces the default May UI blue for tint/primary buttons, sliders and links (darker teal in light mode for contrast), while the LED preview keeps its warm red-orange glow.

## Authentication model

**There is no login inside the app.** The dashboard opens straight onto the family clock. Authentication is intended to live at the edge (Cloudflare Access / Zero Trust) once enabled, exactly like the private `family-hub` setup.

- The browser stores only a local display name (`localStorage["family-clock-name"]`, default `Family`) which is sent as `sender` with messages. A small `Sending as …` chip in the header edits it via a modal.
- The device sync endpoint still authenticates the ESP32-C3 with a separate Bearer `DEVICE_TOKEN` (never exposed to the browser).
- **Until Cloudflare Access is enabled, anyone who knows the URL can view/queue messages.** That is acceptable for a LED clock with no personal or financial data, and the API has guard rails: 8 active messages max, 20 messages/minute, 120 characters, 200-command history cap. Put it behind Access before sharing the URL.

## What it does today

- **Live 32×8 LED preview** on canvas:
  - clock face with HH:MM:SS when idle,
  - draft text while you type,
  - scrolling message for queued/active messages,
  - tap any activity row to replay it.
- **Preview, then confirm before anything is sent.** Every send path — the compose box (`Preview & send`), quick statuses, a birthday **Wish**, or a holiday **Show** — opens a review dialog with a scrolling LED preview, the exact text, duration, priority and sender (`Confirm & send` / `Keep editing` or `Cancel`). Nothing reaches the queue until you confirm.
- **Send a message** (15 / 30 / 60 s, optional "Play next" priority) with live preview while typing.
- **Quick statuses**: Dinner ready, Tea ready, Coming home, Call me, Study time, Good night.
- **Birthdays**: seeded with the five family birthdays from the original firmware (`Papa 24 Apr`, `Mummy 14 May`, `Khushboo Didi 25 May`, `Swati 14 Jun`, `Manshu 12 Nov`). Sorted by next occurrence, "Next up" highlighted, "Today" highlighted in blue, and a **Wish** button that previews `HAPPY BIRTHDAY <NAME>` (30 s, priority 10) before confirming.
- **Holidays 2027 (Uttar Pradesh)**: 52 entries — **27 public/gazetted**, **2 executive-order**, **23 bank-only** (annual bank closing 1 Apr + 2nd/4th Saturdays that do not already fall on a public holiday). Sourced from the UP General Administration Department notification dated 17 Nov 2026. Next public holiday is highlighted on the dashboard; **Browse all 52 holidays** opens a filterable list (`All / Public / Bank / Executive`) with a **Show** button per holiday that previews `TODAY <HOLIDAY>` (10 s) before confirming. Optional/restricted holidays are not included. Moon-sighting festivals (Eid, Muharram, Hazrat Ali Jayanti) may shift by a day. Maharishi Valmiki Jayanti is a public holiday for offices but banks stay open.
- **Family activity** with delivery states: `Queued → Sending → Displayed` / `Failed`; shows sender name, time, duration.
- **Clock settings modal** (gear icon): day/night brightness (0–15) and clock/text flip orientation; saved automatically and versioned.
- **Device health**: Online/Offline badge, Wi-Fi RSSI, last sync, firmware version.
- **OTA firmware update** inside Settings: current clock version, latest version, notes, **Update clock** button. The Worker only offers the update after that click; progress is tracked in D1 and the clock restarts into the new version.
- **Device sync API** for the ESP32-C3 (5 s polling, commands, ACKs, config versions, explicit OTA handoff).

Text is sanitised to the clock's alphabet (A–Z, 0–9, space, `- . : / ( )`) and uppercased, mirroring the firmware.

## Layout

```text
cloud/
├── wrangler.jsonc          Worker + static assets + D1 binding
├── migrations/
│   ├── 0001_init.sql       families, members, devices, configs, commands
│   ├── 0002_birthdays.sql  birthdays + five seeded family birthdays
│   ├── 0003_holidays_2027.sql  UP 2027 calendar (52 entries)
│   └── 0004_ota.sql        ota_status / ota_target columns on devices
├── scripts/build-firmware.mjs  compiles firmware + writes public/firmware manifest/bin
├── src/index.ts            Hono API (state, messages, config, device sync, OTA)
├── web/                    React 19 PWA using May UI
│   ├── index.html
│   ├── public/favicon.svg
│   └── src/{App.tsx,MatrixPreview.tsx,font.ts,styles.css,main.tsx}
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
| `GET` | `/api/family/state` | none (edge gate later) | Device, config, members, activity, quick statuses, birthdays |
| `POST` | `/api/family/messages` | none (edge gate later) | `{ text, durationSec, urgent, sender }` → queues a message |
| `POST` | `/api/family/config` | none (edge gate later) | Partial config update → bumps `configVersion` (no-op if unchanged) |
| `POST` | `/api/family/firmware/update` | none (edge gate later) | Sets `ota_status='requested'` for the latest static firmware manifest |
| `POST` | `/api/device/sync` | Bearer `DEVICE_TOKEN` | Clock telemetry, command delivery, ACKs, config version, calendar, OTA handoff |

### Device sync

`POST /api/device/sync` with `Authorization: Bearer <DEVICE_TOKEN>`:

```json
// request
{
  "fw": "2.0.0",
  "rssi": -29,
  "heap": 182000,
  "uptime": 512,
  "state": "CLOCK",
  "currentText": "",
  "configVersion": 7,
  "calendarVersion": 0,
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
    { "id": "cmd_ef56gh78", "type": "show_message", "text": "DINNER IS READY", "durationSec": 30, "priority": 0 }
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
- Commands are returned once, highest priority first; the device ACKs them on the following sync.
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
- Device flashes only after explicit user approval; failure is reported once and the UI shows **Retry update**.

### Old clock logic in the cloud-sync firmware

The ESP32-C3 `2.2.2-cloud` firmware keeps the original display behaviour:

1. **Manual / cloud messages have highest priority** (queue, `Play next` priority 10 jumps ahead).
2. **Birthdays first**: on a matching date, `HAPPY BIRTHDAY <NAME>` scrolls for 12 s and repeats every 60 s while idle.
3. **Holidays next**: on a matching holiday date (and not a birthday), `TODAY <HOLIDAY TITLE>` scrolls for 10 s and repeats every 30 s while idle.
4. **Morning weather** (06:00–12:00 IST) is skipped on birthdays, as before.
5. **Status scenes** (`NO WIFI`, `SYNCING TIME`) cover connectivity/sync gaps, and the clock face is the idle fallback.
6. Config values map 1:1 to the existing sketch: brightness 0–15, `clockFlipX/Y`, `textFlipX/Y`; holidays/birthdays come from the synced calendar instead of hard-coded arrays.

## Configuration

Only two values exist now:

- `FAMILY_NAME` — plain var in `wrangler.jsonc` (`Family Clock`; not shown as a surname/title in the UI).
- `DEVICE_TOKEN` — Worker secret, 48 hex chars; also kept in `.dev.vars` for local dev. Generate with `openssl rand -hex 24`.

```bash
npx wrangler secret put DEVICE_TOKEN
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
  -d '{"text":"DINNER IS READY","durationSec":30,"sender":"Papa"}' \
  https://<worker-url>/api/family/messages

# simulate the clock syncing
curl -H "Authorization: Bearer <DEVICE_TOKEN>" -H 'Content-Type: application/json' \
  -d '{"fw":"2.0.0","rssi":-29,"heap":180000,"uptime":120,"state":"CLOCK","configVersion":0}' \
  https://<worker-url>/api/device/sync
```

## Tested end-to-end

With Playwright (Chromium) against the deployed Worker:

- direct no-auth landing → **Family Clock** header (no surname/title), no console errors;
- name chip → modal → save → header updates and persists in localStorage;
- settings gear → modal → flip toggle writes through and increments `configVersion`; brightness sliders work;
- typing shows the draft in the LED preview;
- **Preview & send** opens the review modal without adding anything to the server queue (queue stayed at 5); **Keep editing** preserves the draft; intercepted **Confirm & send** posted the expected payload and cleared the box;
- quick statuses (`Tea ready`) and birthday **Wish** both open the review modal first;
- Holidays modal: filters show All 52 / Public 27 / Bank 23 / Executive 2; **Show** on Makar Sankranti previews `TODAY MAKAR SANKRANTI` for 10 s before confirming (no test messages left on the server);
- replay works by tapping an activity row;
- light/dark themes and 390 px mobile layout with no horizontal overflow.
