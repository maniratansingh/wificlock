import { Hono } from 'hono'

type Bindings = {
  DB: D1Database
  ASSETS: Fetcher
  FAMILY_NAME?: string
  DEVICE_TOKEN?: string
  DEVICE_TOKEN_OLD?: string
  ADMIN_PASSWORD?: string
}

type DeviceRow = {
  id: string
  family_id: string
  name: string
  firmware: string | null
  rssi: number | null
  heap: number | null
  uptime_s: number | null
  state: string | null
  current_text: string | null
  last_seen_at: number | null
  ota_status: string | null
  ota_target: string | null
  created_at: number
}

type ClockNodeRow = {
  id: string
  firmware: string | null
  rssi: number | null
  heap: number | null
  uptime_s: number | null
  state: string | null
  current_text: string | null
  last_seen_at: number | null
  ota_verified_version: string | null
}

type FirmwareManifest = {
  version: string
  file: string
  sha256: string
  size: number
  notes?: string
  builtAt?: string
}

// Per-isolate cache of the static /firmware/manifest.json asset. A new deployment
// creates fresh isolates, so a newly published manifest is picked up automatically.
let firmwareManifestCache: FirmwareManifest | null | undefined

async function getLatestFirmware(env: Bindings, origin: string): Promise<FirmwareManifest | null> {
  if (firmwareManifestCache !== undefined) return firmwareManifestCache
  try {
    const res = await env.ASSETS.fetch(new URL('/firmware/manifest.json', origin).toString())
    if (!res.ok) {
      firmwareManifestCache = null
      return null
    }
    const raw = (await res.json()) as Partial<FirmwareManifest>
    if (!raw.version || !raw.file || !raw.sha256) {
      firmwareManifestCache = null
      return null
    }
    firmwareManifestCache = {
      version: String(raw.version),
      file: String(raw.file),
      sha256: String(raw.sha256),
      size: Number(raw.size) || 0,
      notes: raw.notes ? String(raw.notes) : '',
      builtAt: raw.builtAt ? String(raw.builtAt) : undefined,
    }
  } catch {
    firmwareManifestCache = null
  }
  return firmwareManifestCache
}

const ALLOWED_OTA_STATUSES = ['downloading', 'verifying', 'rebooting', 'failed', 'done'] as const

type CommandRow = {
  id: string
  device_id: string
  member_id: string | null
  member_name: string
  kind: string
  text: string
  duration_s: number
  repeat_count: number
  priority: number
  status: string
  created_at: number
  delivered_at: number | null
  completed_at: number | null
}

type ClockConfig = {
  brightnessDay: number
  brightnessNight: number
  clockFlipX: boolean
  clockFlipY: boolean
  textFlipX: boolean
  textFlipY: boolean
  timezone: string
}

const app = new Hono<{ Bindings: Bindings }>()

const FAMILY_ID = 'singh'
const DEVICE_ID = 'hall-clock'
const DEVICE_NAME = 'Hall Clock'
const ONLINE_WINDOW_MS = 45_000
// Staged OTA health checks: a clock counts as verified on the new firmware only
// after it reports a known state, enough free heap, and at least 45 s of stable
// uptime (longer than the firmware's own 30 s rollback-validation window).
// Only the single stored canary clock is ever offered the update.
const OTA_HEALTH_MIN_HEAP = 60_000
const OTA_HEALTH_MIN_UPTIME_S = 45
const MAX_QUEUED = 8
const ACTIVITY_LIMIT = 10 // keep only the latest 10 messages in D1 + activity feed
const DEFAULT_REPEAT_COUNT = 2
const MIN_REPEAT_COUNT = 1
const MAX_REPEAT_COUNT = 6
// Bump this whenever birthdays or the holiday table change so clocks re-pull the calendar.
const CALENDAR_VERSION = 1
// Base rows only need seeding once per Worker isolate; avoids 3 D1 writes on every poll/sync.
let baseReady = false
const ALLOWED_STATES = ['CLOCK', 'MANUAL', 'BIRTHDAY', 'HOLIDAY', 'WEATHER', 'STATUS', 'BLE', 'MUSIC'] as const

const DEFAULT_CONFIG: ClockConfig = {
  brightnessDay: 3,
  brightnessNight: 1,
  clockFlipX: false,
  clockFlipY: true,
  textFlipX: false,
  textFlipY: false,
  timezone: 'Asia/Kolkata',
}

const QUICK_STATUSES = [
  { label: 'Dinner ready', text: 'DINNER IS READY' },
  { label: 'Tea ready', text: 'TEA IS READY' },
  { label: 'Coming home', text: 'COMING HOME SOON' },
  { label: 'Call me', text: 'PLEASE CALL ME' },
  { label: 'Study time', text: 'STUDY TIME' },
  { label: 'Good night', text: 'GOOD NIGHT' },
]

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

const enc = new TextEncoder()

/** Constant-time-ish comparison for the device token; hashing equalises length. */
async function safeEqual(a: string, b: string): Promise<boolean> {
  const ha = new Uint8Array(await crypto.subtle.digest('SHA-256', enc.encode(a)))
  const hb = new Uint8Array(await crypto.subtle.digest('SHA-256', enc.encode(b)))
  let diff = 0
  for (let i = 0; i < ha.length; i++) diff |= ha[i] ^ hb[i]
  return diff === 0
}

/** Management page password check (Worker secret ADMIN_PASSWORD). */
async function isAdminRequest(env: Bindings, request: Request): Promise<boolean> {
  if (!env.ADMIN_PASSWORD) return false
  const provided = (request.headers.get('x-admin-password') || '').trim()
  return provided.length > 0 && (await safeEqual(provided, env.ADMIN_PASSWORD))
}

function cleanName(value: unknown): string {
  return String(value ?? '')
    .replace(/[\u0000-\u001f\u007f<>]/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, 24)
}

/** Mirrors the clock's on-device sanitizer: uppercase, plain ASCII, limited set. */
function cleanMessage(value: unknown): string {
  return String(value ?? '')
    .toUpperCase()
    .replace(/[^A-Z0-9 \-.:/()]/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, 120)
}

/** Board identity for multi-clock mirroring: normalized MAC, or `legacy` for pre-2.4.6 firmware. */
function normalizeNodeId(value: unknown): string {
  const clean = String(value ?? '')
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9:-]/g, '')
    .slice(0, 32)
  return clean || 'legacy'
}

function asInt(value: unknown, fallback: number | null, min: number, max: number): number | null {
  const n = typeof value === 'number' ? value : Number(value)
  if (!Number.isFinite(n)) return fallback
  return Math.min(max, Math.max(min, Math.round(n)))
}

/** Older clients / history used seconds; map them onto the repeat-count model. */
function repeatFromLegacyDuration(durationSec: number): number {
  if (durationSec <= 20) return 1
  if (durationSec <= 35) return 2
  if (durationSec <= 50) return 3
  if (durationSec <= 70) return 4
  return 6
}

/** Legacy duration_s value for older firmware still in the field during OTA. */
function legacyDurationSec(repeatCount: number): number {
  if (repeatCount <= 1) return 15
  if (repeatCount === 2) return 30
  if (repeatCount === 3) return 45
  if (repeatCount === 4) return 60
  return 90
}

function parseRepeatCount(body: Record<string, unknown>, fallback = DEFAULT_REPEAT_COUNT): number {
  if (body.repeatCount !== undefined && body.repeatCount !== null) {
    return asInt(body.repeatCount, fallback, MIN_REPEAT_COUNT, MAX_REPEAT_COUNT) ?? fallback
  }
  if (body.durationSec !== undefined && body.durationSec !== null) {
    const legacy = asInt(body.durationSec, 30, 10, 120) ?? 30
    return repeatFromLegacyDuration(legacy)
  }
  return fallback
}

function parseConfig(raw: string | null | undefined): ClockConfig {
  try {
    const parsed = JSON.parse(raw || '{}') as Partial<ClockConfig>
    return {
      brightnessDay: asInt(parsed.brightnessDay, DEFAULT_CONFIG.brightnessDay, 0, 15) ?? DEFAULT_CONFIG.brightnessDay,
      brightnessNight: asInt(parsed.brightnessNight, DEFAULT_CONFIG.brightnessNight, 0, 15) ?? DEFAULT_CONFIG.brightnessNight,
      clockFlipX: parsed.clockFlipX === true,
      clockFlipY: parsed.clockFlipY !== false,
      textFlipX: parsed.textFlipX === true,
      textFlipY: parsed.textFlipY === true,
      timezone: typeof parsed.timezone === 'string' && parsed.timezone.length <= 40 ? parsed.timezone : DEFAULT_CONFIG.timezone,
    }
  } catch {
    return { ...DEFAULT_CONFIG }
  }
}

async function readJson(request: Request): Promise<Record<string, unknown>> {
  try {
    const value = await request.json()
    return value && typeof value === 'object' ? (value as Record<string, unknown>) : {}
  } catch {
    return {}
  }
}

async function ensureBase(env: Bindings): Promise<void> {
  if (baseReady) return
  const now = Date.now()
  await env.DB.batch([
    env.DB.prepare(
      'INSERT OR IGNORE INTO families (id, name, created_at) VALUES (?, ?, ?)',
    ).bind(FAMILY_ID, env.FAMILY_NAME || 'Family Clock', now),
    env.DB.prepare(
      'INSERT OR IGNORE INTO devices (id, family_id, name, created_at) VALUES (?, ?, ?, ?)',
    ).bind(DEVICE_ID, FAMILY_ID, DEVICE_NAME, now),
    env.DB.prepare(
      'INSERT OR IGNORE INTO configs (device_id, version, data, updated_at) VALUES (?, 1, ?, ?)',
    ).bind(DEVICE_ID, JSON.stringify(DEFAULT_CONFIG), now),
  ])
  baseReady = true
}

/** Lightweight name attribution — no login. Names are upserted only when used. */
async function getOrCreateMember(env: Bindings, rawName: unknown): Promise<{ id: string; name: string }> {
  const name = cleanName(rawName) || 'Family'
  const existing = await env.DB.prepare(
    'SELECT id, name FROM members WHERE family_id = ? AND lower(name) = lower(?)',
  ).bind(FAMILY_ID, name).first<{ id: string; name: string }>()
  if (existing) return existing

  const id = crypto.randomUUID()
  const now = Date.now()
  await env.DB.prepare(
    'INSERT INTO members (id, family_id, name, created_at, last_seen_at) VALUES (?, ?, ?, ?, ?)',
  ).bind(id, FAMILY_ID, name, now, now).run()
  return { id, name }
}

// Drop old completed history beyond ACTIVITY_LIMIT, never touching queued/delivered
// messages. Keeps D1 small and the activity card uncluttered.
async function pruneCommands(env: Bindings): Promise<void> {
  await env.DB.batch([
    env.DB.prepare(
      `DELETE FROM commands
        WHERE device_id = ?
          AND status NOT IN ('queued', 'delivered')
          AND id NOT IN (
            SELECT id FROM commands WHERE device_id = ? ORDER BY created_at DESC LIMIT ?
          )`,
    ).bind(DEVICE_ID, DEVICE_ID, ACTIVITY_LIMIT),
    env.DB.prepare(
      'DELETE FROM clock_deliveries WHERE command_id NOT IN (SELECT id FROM commands WHERE device_id = ?)',
    ).bind(DEVICE_ID),
  ])
}

// ---------------------------------------------------------------------------
// State payload
// ---------------------------------------------------------------------------

async function buildFamilyState(env: Bindings, origin: string) {
  const now = Date.now()
  await ensureBase(env)
  const latestFirmware = await getLatestFirmware(env, origin)

  const family = await env.DB.prepare('SELECT id, name FROM families WHERE id = ?')
    .bind(FAMILY_ID)
    .first<{ id: string; name: string }>()
  const device = await env.DB.prepare('SELECT * FROM devices WHERE id = ?')
    .bind(DEVICE_ID)
    .first<DeviceRow>()
  const { results: nodeRows } = await env.DB.prepare(
    `SELECT id, firmware, rssi, heap, uptime_s, state, current_text, last_seen_at
       FROM clock_nodes WHERE device_id = ? ORDER BY last_seen_at DESC`,
  ).bind(DEVICE_ID).all<ClockNodeRow>()
  const configRow = await env.DB.prepare('SELECT version, data FROM configs WHERE device_id = ?')
    .bind(DEVICE_ID)
    .first<{ version: number; data: string }>()
  const { results: memberRows } = await env.DB.prepare(
    'SELECT id, name FROM members WHERE family_id = ? ORDER BY created_at ASC',
  ).bind(FAMILY_ID).all<{ id: string; name: string }>()
  const { results: commandRows } = await env.DB.prepare(
    'SELECT * FROM commands WHERE device_id = ? ORDER BY created_at DESC LIMIT ?',
  ).bind(DEVICE_ID, ACTIVITY_LIMIT).all<CommandRow>()
  const activeRow = await env.DB.prepare(
    "SELECT COUNT(*) AS n FROM commands WHERE device_id = ? AND status IN ('queued', 'delivered')",
  ).bind(DEVICE_ID).first<{ n: number }>()
  const { results: birthdayRows } = await env.DB.prepare(
    'SELECT id, name, day, month FROM birthdays ORDER BY month ASC, day ASC',
  ).all<{ id: string; name: string; day: number; month: number }>()
  const { results: holidayRows } = await env.DB.prepare(
    'SELECT id, year, month, day, title, category FROM holidays ORDER BY year ASC, month ASC, day ASC, category ASC',
  ).all<{ id: string; year: number; month: number; day: number; title: string; category: string }>()
  const { results: scheduleRows } = await env.DB.prepare(
    'SELECT id, text, hour, minute, days_mask, duration_s, repeat_count, enabled FROM schedules WHERE device_id = ? ORDER BY hour ASC, minute ASC, created_at ASC',
  ).bind(DEVICE_ID).all<{ id: string; text: string; hour: number; minute: number; days_mask: number; duration_s: number; repeat_count: number; enabled: number }>()

  const config = parseConfig(configRow?.data)
  const realNodeRows = nodeRows.filter((node) => node.id !== 'legacy')
  const effectiveNodes = realNodeRows.length > 0 ? realNodeRows : nodeRows
  const onlineNodes = effectiveNodes.filter((node) => node.last_seen_at !== null && now - node.last_seen_at <= ONLINE_WINDOW_MS)
  const newestNode = effectiveNodes[0]
  const behindNode = latestFirmware
    ? effectiveNodes.find((node) => (node.firmware || '') !== latestFirmware.version)
    : undefined
  const hasNodes = effectiveNodes.length > 0
  const lastSeenAt = hasNodes
    ? Math.max(...effectiveNodes.map((node) => node.last_seen_at ?? 0))
    : device?.last_seen_at ?? null
  const online = hasNodes
    ? onlineNodes.length > 0
    : lastSeenAt !== null && now - lastSeenAt <= ONLINE_WINDOW_MS
  const telemetryNode = onlineNodes[0] ?? newestNode ?? null
  const aggregateFirmware = hasNodes
    ? (behindNode ? behindNode.firmware : newestNode?.firmware) ?? null
    : device?.firmware || null

  return {
    serverTime: now,
    family: { id: FAMILY_ID, name: family?.name || env.FAMILY_NAME || 'Singh Family' },
    device: {
      id: DEVICE_ID,
      name: device?.name || DEVICE_NAME,
      online,
      lastSeenAt,
      firmware: aggregateFirmware,
      rssi: telemetryNode?.rssi ?? device?.rssi ?? null,
      heap: telemetryNode?.heap ?? device?.heap ?? null,
      uptimeS: telemetryNode?.uptime_s ?? device?.uptime_s ?? null,
      state: telemetryNode?.state || device?.state || null,
      currentText: telemetryNode?.current_text || device?.current_text || null,
      otaStatus: device?.ota_status || null,
      otaTarget: device?.ota_target || null,
      clocksTotal: effectiveNodes.length,
      clocksOnline: onlineNodes.length,
    },
    firmware: latestFirmware
      ? {
          latest: latestFirmware.version,
          size: latestFirmware.size,
          notes: latestFirmware.notes || '',
          builtAt: latestFirmware.builtAt || null,
        }
      : null,
    config,
    configVersion: configRow?.version ?? 1,
    members: memberRows,
    activity: commandRows.map((row) => ({
      id: row.id,
      text: row.text,
      repeatCount: row.repeat_count,
      durationSec: row.duration_s,
      priority: row.priority,
      status: row.status,
      createdAt: row.created_at,
      deliveredAt: row.delivered_at,
      completedAt: row.completed_at,
      memberId: row.member_id,
      memberName: row.member_name,
    })),
    queueCount: activeRow?.n ?? 0,
    quickStatuses: QUICK_STATUSES,
    birthdays: birthdayRows,
    holidays: holidayRows,
    schedules: scheduleRows.map((row) => ({
      id: row.id,
      text: row.text,
      hour: row.hour,
      minute: row.minute,
      daysMask: row.days_mask,
      repeatCount: row.repeat_count,
      durationSec: row.duration_s,
      enabled: row.enabled === 1,
    })),
  }
}

async function getScheduleVersion(env: Bindings): Promise<number> {
  const row = await env.DB.prepare('SELECT COALESCE(MAX(updated_at), 0) AS v FROM schedules WHERE device_id = ?')
    .bind(DEVICE_ID)
    .first<{ v: number }>()
  return Number(row?.v ?? 0)
}

// ---------------------------------------------------------------------------
// Middleware
// ---------------------------------------------------------------------------

app.use('/api/*', async (c, next) => {
  await next()
  c.header('Cache-Control', 'no-store')
  c.header('X-Content-Type-Options', 'nosniff')
  c.header('Referrer-Policy', 'no-referrer')
  c.header('X-Frame-Options', 'DENY')
})

app.get('/api/health', (c) => c.json({ ok: true, service: 'singh-family-clock', time: Date.now() }))

// Firmware manifest is public; the .bin embeds device credentials and must
// only be downloadable by an authenticated clock with the device token.
app.get('/firmware/:file', async (c) => {
  const file = c.req.param('file')
  if (!/^[A-Za-z0-9._-]+$/.test(file)) return c.json({ error: 'Not found.' }, 404)
  if (file !== 'manifest.json') {
    if (!file.endsWith('.bin')) return c.json({ error: 'Not found.' }, 404)
    const auth = c.req.header('authorization') || ''
    const token = auth.replace(/^Bearer\s+/i, '').trim()
    const tokenOk =
      (!!c.env.DEVICE_TOKEN && (await safeEqual(token, c.env.DEVICE_TOKEN))) ||
      (!!c.env.DEVICE_TOKEN_OLD && (await safeEqual(token, c.env.DEVICE_TOKEN_OLD)))
    if (!tokenOk) return c.json({ error: 'Unauthorized firmware download.' }, 401)
  }
  return c.env.ASSETS.fetch(new URL(`/firmware/${file}`, new URL(c.req.url).origin).toString())
})


// ---------------------------------------------------------------------------
// Management page API (password protected; header X-Admin-Password)
// ---------------------------------------------------------------------------

app.get('/api/admin/state', async (c) => {
  if (!c.env.ADMIN_PASSWORD) return c.json({ error: 'Management password is not configured.' }, 503)
  if (!(await isAdminRequest(c.env, c.req.raw))) return c.json({ error: 'Invalid password.' }, 401)

  await ensureBase(c.env)
  const now = Date.now()
  const origin = new URL(c.req.url).origin
  const latestFirmware = await getLatestFirmware(c.env, origin)
  const device = await c.env.DB.prepare('SELECT ota_status, ota_target, ota_canary FROM devices WHERE id = ?')
    .bind(DEVICE_ID)
    .first<{ ota_status: string | null; ota_target: string | null; ota_canary: string | null }>()
  const { results: nodeRows } = await c.env.DB.prepare(
    `SELECT id, firmware, rssi, heap, uptime_s, state, current_text, last_seen_at, ota_verified_version
       FROM clock_nodes
      WHERE device_id = ? AND id <> 'legacy'
      ORDER BY last_seen_at DESC`,
  ).bind(DEVICE_ID).all<{
    id: string
    firmware: string | null
    rssi: number | null
    heap: number | null
    uptime_s: number | null
    state: string | null
    current_text: string | null
    last_seen_at: number | null
    ota_verified_version: string | null
  }>()
  const latest = latestFirmware?.version ?? null
  const clocks = nodeRows.map((row) => ({
    id: row.id,
    firmware: row.firmware || null,
    online: row.last_seen_at !== null && now - row.last_seen_at <= ONLINE_WINDOW_MS,
    lastSeenAt: row.last_seen_at,
    rssi: row.rssi,
    heap: row.heap,
    uptimeS: row.uptime_s,
    state: row.state,
    currentText: row.current_text,
    otaVerifiedVersion: row.ota_verified_version || null,
  }))
  const online = clocks.filter((clock) => clock.online).length
  const outdated = latest ? clocks.filter((clock) => clock.firmware !== latest).length : 0
  const verified = latest ? clocks.filter((clock) => clock.otaVerifiedVersion === latest).length : 0
  const otaStatus = device?.ota_status || null
  const canary = otaStatus === 'requested' ? device?.ota_canary || null : null
  return c.json({
    serverTime: now,
    firmware: latestFirmware
      ? {
          latest: latestFirmware.version,
          size: latestFirmware.size,
          notes: latestFirmware.notes || '',
          builtAt: latestFirmware.builtAt || null,
        }
      : null,
    ota: {
      status: otaStatus,
      target: device?.ota_target || null,
      verified,
      total: clocks.length,
      canary,
    },
    summary: {
      total: clocks.length,
      online,
      outdated,
      upToDate: clocks.length - outdated,
    },
    clocks,
  })
})

async function pickOtaCanary(env: Bindings, target: string, now: number): Promise<string | null> {
  const online = await env.DB.prepare(
    `SELECT id FROM clock_nodes
      WHERE device_id = ? AND id <> 'legacy'
        AND (ota_verified_version IS NULL OR ota_verified_version <> ?)
        AND last_seen_at IS NOT NULL AND last_seen_at >= ?
      ORDER BY id ASC
      LIMIT 1`,
  ).bind(DEVICE_ID, target, now - ONLINE_WINDOW_MS).first<{ id: string }>()
  if (online?.id) return online.id

  const any = await env.DB.prepare(
    `SELECT id FROM clock_nodes
      WHERE device_id = ? AND id <> 'legacy'
        AND (ota_verified_version IS NULL OR ota_verified_version <> ?)
      ORDER BY id ASC
      LIMIT 1`,
  ).bind(DEVICE_ID, target).first<{ id: string }>()
  return any?.id ?? null
}

async function startStagedUpdate(env: Bindings, target: string) {
  const { results: nodeRows } = await env.DB.prepare(
    "SELECT firmware FROM clock_nodes WHERE device_id = ? AND id <> 'legacy'",
  ).bind(DEVICE_ID).all<{ firmware: string | null }>()
  const upToDate = nodeRows.length > 0 && nodeRows.every((node) => node.firmware === target)
  if (upToDate) {
    return {
      ok: true,
      alreadyUpToDate: true,
      target,
      message: 'All clocks are already on the latest firmware.',
    }
  }

  const now = Date.now()
  await env.DB.batch([
    env.DB.prepare(
      "UPDATE devices SET ota_status = 'requested', ota_target = ?, ota_canary = NULL WHERE id = ?",
    ).bind(target, DEVICE_ID),
    env.DB.prepare(
      `UPDATE clock_nodes
          SET ota_verified_version = CASE WHEN firmware = ? THEN ? ELSE NULL END
        WHERE device_id = ? AND id <> 'legacy'`,
    ).bind(target, target, DEVICE_ID),
  ])
  const canary = await pickOtaCanary(env, target, now)
  await env.DB.prepare('UPDATE devices SET ota_canary = ? WHERE id = ?')
    .bind(canary, DEVICE_ID)
    .run()
  return {
    ok: true,
    target,
    staged: true,
    canary,
    message: canary
      ? `Update to ${target} requested, one clock at a time. First clock: ${canary}. The next clock is offered the update only after this clock comes back online on ${target} and passes health checks.`
      : `Update to ${target} requested, one clock at a time. Waiting for a clock to check in.`,
  }
}

app.post('/api/admin/firmware/update', async (c) => {
  if (!c.env.ADMIN_PASSWORD) return c.json({ error: 'Management password is not configured.' }, 503)
  if (!(await isAdminRequest(c.env, c.req.raw))) return c.json({ error: 'Invalid password.' }, 401)

  await ensureBase(c.env)
  const origin = new URL(c.req.url).origin
  const manifest = await getLatestFirmware(c.env, origin)
  if (!manifest) return c.json({ error: 'No firmware release is published yet.' }, 404)

  return c.json(await startStagedUpdate(c.env, manifest.version))
})

// ---------------------------------------------------------------------------
// Family routes — no app-level auth by design; gate the deployment at the edge
// (Cloudflare Access) when privacy is needed.
// ---------------------------------------------------------------------------

app.get('/api/family/state', async (c) => c.json(await buildFamilyState(c.env, new URL(c.req.url).origin)))

app.post('/api/family/firmware/update', async (c) => {
  await ensureBase(c.env)
  const origin = new URL(c.req.url).origin
  const manifest = await getLatestFirmware(c.env, origin)
  if (!manifest) return c.json({ error: 'No firmware release is published yet.' }, 404)
  return c.json(await startStagedUpdate(c.env, manifest.version))
})

app.post('/api/family/messages', async (c) => {
  await ensureBase(c.env)
  const body = await readJson(c.req.raw)
  const text = cleanMessage(body.text)
  if (!text) return c.json({ error: 'Write a message using letters and numbers.' }, 400)

  const repeatCount = parseRepeatCount(body)
  const durationSec = legacyDurationSec(repeatCount)
  const priority = 0 // FIFO only — messages display in the order they are sent
  const sender = await getOrCreateMember(c.env, body.sender)

  const active = await c.env.DB.prepare(
    "SELECT COUNT(*) AS n FROM commands WHERE device_id = ? AND status IN ('queued', 'delivered')",
  ).bind(DEVICE_ID).first<{ n: number }>()
  if ((active?.n ?? 0) >= MAX_QUEUED) {
    return c.json({ error: 'The clock queue is full. Wait for a message or two to finish.' }, 429)
  }

  const now = Date.now()
  const recent = await c.env.DB.prepare(
    'SELECT COUNT(*) AS n FROM commands WHERE device_id = ? AND created_at > ?',
  ).bind(DEVICE_ID, now - 60_000).first<{ n: number }>()
  if ((recent?.n ?? 0) >= 20) {
    return c.json({ error: 'The clock is getting a lot of messages. Try again in a minute.' }, 429)
  }

  const id = `cmd_${crypto.randomUUID().slice(0, 8)}`
  await c.env.DB.prepare(
    `INSERT INTO commands
      (id, device_id, member_id, member_name, kind, text, duration_s, repeat_count, priority, status, created_at)
     VALUES (?, ?, ?, ?, 'message', ?, ?, ?, ?, 'queued', ?)`,
  ).bind(id, DEVICE_ID, sender.id, sender.name, text, durationSec, repeatCount, priority, now).run()
  await pruneCommands(c.env)

  return c.json(
    {
      command: {
        id,
        text,
        repeatCount,
        durationSec,
        priority: 0,
        status: 'queued',
        createdAt: now,
        memberId: sender.id,
        memberName: sender.name,
      },
    },
    201,
  )
})

app.post('/api/family/config', async (c) => {
  await ensureBase(c.env)
  const body = await readJson(c.req.raw)
  const row = await c.env.DB.prepare('SELECT version, data FROM configs WHERE device_id = ?')
    .bind(DEVICE_ID)
    .first<{ version: number; data: string }>()
  const next = parseConfig(row?.data)
  const before = JSON.stringify(next)

  if (body.brightnessDay !== undefined) next.brightnessDay = asInt(body.brightnessDay, next.brightnessDay, 0, 15) ?? next.brightnessDay
  if (body.brightnessNight !== undefined) next.brightnessNight = asInt(body.brightnessNight, next.brightnessNight, 0, 15) ?? next.brightnessNight
  if (body.clockFlipX !== undefined) next.clockFlipX = body.clockFlipX === true
  if (body.clockFlipY !== undefined) next.clockFlipY = body.clockFlipY === true
  if (body.textFlipX !== undefined) next.textFlipX = body.textFlipX === true
  if (body.textFlipY !== undefined) next.textFlipY = body.textFlipY === true

  // No-op config writes must not bump the version or churn the clock.
  if (row && JSON.stringify(next) === before) {
    return c.json({ config: next, configVersion: row.version, unchanged: true })
  }

  const version = (row?.version ?? 1) + 1
  const now = Date.now()
  await c.env.DB.prepare(
    'UPDATE configs SET version = ?, data = ?, updated_at = ? WHERE device_id = ?',
  ).bind(version, JSON.stringify(next), now, DEVICE_ID).run()

  return c.json({ config: next, configVersion: version })
})

// ---------------------------------------------------------------------------
// Daily scheduled messages
// ---------------------------------------------------------------------------

app.post('/api/family/schedules', async (c) => {
  await ensureBase(c.env)
  const body = await readJson(c.req.raw)
  const text = cleanMessage(body.text)
  if (!text) return c.json({ error: 'Write a message using letters and numbers.' }, 400)

  const hour = asInt(body.hour, -1, 0, 23)
  const minute = asInt(body.minute, -1, 0, 59)
  if (hour === null || hour < 0 || minute === null || minute < 0) {
    return c.json({ error: 'Pick a valid time.' }, 400)
  }
  const daysMask = asInt(body.daysMask, 127, 1, 127) ?? 127
  const repeatCount = parseRepeatCount(body)
  const durationSec = legacyDurationSec(repeatCount)

  const count = await c.env.DB.prepare('SELECT COUNT(*) AS n FROM schedules WHERE device_id = ?')
    .bind(DEVICE_ID)
    .first<{ n: number }>()
  if ((count?.n ?? 0) >= 12) return c.json({ error: 'You can keep up to 12 daily messages.' }, 429)

  const now = Date.now()
  const id = `sch_${crypto.randomUUID().slice(0, 8)}`
  await c.env.DB.prepare(
    `INSERT INTO schedules (id, device_id, text, hour, minute, days_mask, duration_s, repeat_count, enabled, created_at, updated_at)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?)`,
  ).bind(id, DEVICE_ID, text, hour, minute, daysMask, durationSec, repeatCount, now, now).run()

  return c.json(
    { schedule: { id, text, hour, minute, daysMask, repeatCount, durationSec, enabled: true } },
    201,
  )
})

app.patch('/api/family/schedules/:id', async (c) => {
  await ensureBase(c.env)
  const id = c.req.param('id')
  const body = await readJson(c.req.raw)
  if (body.enabled === undefined) return c.json({ error: 'Nothing to update.' }, 400)
  const enabled = body.enabled === true ? 1 : 0
  const res = await c.env.DB.prepare(
    'UPDATE schedules SET enabled = ?, updated_at = ? WHERE id = ? AND device_id = ?',
  ).bind(enabled, Date.now(), id, DEVICE_ID).run()
  if (!res.meta.changes) return c.json({ error: 'Daily message not found.' }, 404)
  return c.json({ ok: true, enabled: enabled === 1 })
})

app.delete('/api/family/schedules/:id', async (c) => {
  await ensureBase(c.env)
  const id = c.req.param('id')
  const res = await c.env.DB.prepare('DELETE FROM schedules WHERE id = ? AND device_id = ?')
    .bind(id, DEVICE_ID)
    .run()
  if (!res.meta.changes) return c.json({ error: 'Daily message not found.' }, 404)
  return c.json({ ok: true })
})

// ---------------------------------------------------------------------------
// Device route (Bearer token) — called by the ESP32-C3 clock
// ---------------------------------------------------------------------------

app.post('/api/device/sync', async (c) => {
  if (!c.env.DEVICE_TOKEN) return c.json({ error: 'Device token is not configured.' }, 503)
  const auth = c.req.header('authorization') || ''
  const token = auth.replace(/^Bearer\s+/i, '').trim()
  const tokenOk =
    (await safeEqual(token, c.env.DEVICE_TOKEN)) ||
    (!!c.env.DEVICE_TOKEN_OLD && (await safeEqual(token, c.env.DEVICE_TOKEN_OLD)))
  if (!tokenOk) {
    return c.json({ error: 'Unauthorized device.' }, 401)
  }

  await ensureBase(c.env)
  const body = await readJson(c.req.raw)
  const now = Date.now()
  const origin = new URL(c.req.url).origin
  const latestFirmware = await getLatestFirmware(c.env, origin)
  const nodeId = normalizeNodeId(body.nodeId)

  // 1. Apply acknowledgements from this clock board.
  const acks = Array.isArray(body.acks) ? body.acks.slice(0, 20) : []
  for (const rawAck of acks) {
    const ack = rawAck as Record<string, unknown>
    const id = String(ack.id ?? '')
    if (!id) continue
    const status = ack.status === 'failed' ? 'failed' : 'displayed'
    const statements = [
      c.env.DB.prepare(
        `INSERT INTO clock_deliveries (command_id, node_id, status, delivered_at, completed_at)
         VALUES (?, ?, 'delivered', ?, NULL)
         ON CONFLICT(command_id, node_id) DO NOTHING`,
      ).bind(id, nodeId, now),
      c.env.DB.prepare(
        'UPDATE clock_deliveries SET status = ?, completed_at = ? WHERE command_id = ? AND node_id = ?',
      ).bind(status, now, id, nodeId),
    ]
    if (status === 'displayed') {
      statements.push(
        c.env.DB.prepare(
          "UPDATE commands SET status = 'displayed', completed_at = COALESCE(completed_at, ?) WHERE id = ? AND device_id = ? AND status IN ('queued', 'delivered')",
        ).bind(now, id, DEVICE_ID),
      )
    }
    await c.env.DB.batch(statements)
  }
  if (acks.length) await pruneCommands(c.env)

  // 2. Save this board's telemetry in clock_nodes (one row per physical clock).
  const firmware = body.fw ? String(body.fw).slice(0, 32) : null
  const rssi = asInt(body.rssi, null, -150, 0)
  const heap = asInt(body.heap, null, 0, 2_000_000)
  const uptimeS = asInt(body.uptime, null, 0, 2_000_000_000)
  const rawState = typeof body.state === 'string' ? body.state.toUpperCase() : ''
  const state = (ALLOWED_STATES as readonly string[]).includes(rawState) ? rawState : 'UNKNOWN'
  const currentText = body.currentText ? cleanMessage(body.currentText).slice(0, 80) : null

  const existingNode = await c.env.DB.prepare('SELECT created_at FROM clock_nodes WHERE id = ? AND device_id = ?')
    .bind(nodeId, DEVICE_ID)
    .first<{ created_at: number }>()
  const nodeCreatedAt = existingNode?.created_at ?? now
  await c.env.DB.prepare(
    `INSERT INTO clock_nodes
       (id, device_id, firmware, rssi, heap, uptime_s, state, current_text, last_seen_at, created_at)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
     ON CONFLICT(id) DO UPDATE SET
       device_id = excluded.device_id,
       firmware = excluded.firmware,
       rssi = excluded.rssi,
       heap = excluded.heap,
       uptime_s = excluded.uptime_s,
       state = excluded.state,
       current_text = excluded.current_text,
       last_seen_at = excluded.last_seen_at`,
  ).bind(nodeId, DEVICE_ID, firmware, rssi, heap, uptimeS, state, currentText, now, nodeCreatedAt).run()

  const existingOta = await c.env.DB.prepare('SELECT ota_status, ota_target, ota_canary FROM devices WHERE id = ?')
    .bind(DEVICE_ID)
    .first<{ ota_status: string | null; ota_target: string | null; ota_canary: string | null }>()
  let otaStatus = existingOta?.ota_status ?? null
  let otaTarget = existingOta?.ota_target ?? null
  let otaCanary = existingOta?.ota_canary ?? null
  const incomingOta = typeof body.otaStatus === 'string' ? body.otaStatus.toLowerCase() : ''
  if (incomingOta === 'failed') {
    otaStatus = 'failed'
    otaCanary = null
    if (body.otaTarget) otaTarget = String(body.otaTarget).slice(0, 32)
  }

  // Staged OTA health checks: mark this board verified on the target only after
  // it reports the target firmware with a known state, sufficient heap, and at
  // least 10 seconds of stable uptime. Until then it remains the single canary
  // and no other clock is offered the update.
  if (latestFirmware && firmware === latestFirmware.version && otaStatus !== 'failed') {
    const healthy =
      state !== 'UNKNOWN' &&
      heap !== null && heap >= OTA_HEALTH_MIN_HEAP &&
      uptimeS !== null && uptimeS >= OTA_HEALTH_MIN_UPTIME_S
    if (healthy) {
      await c.env.DB.prepare(
        `UPDATE clock_nodes
            SET ota_verified_version = ?
          WHERE id = ? AND device_id = ?
            AND (ota_verified_version IS NULL OR ota_verified_version <> ?)`,
      ).bind(latestFirmware.version, nodeId, DEVICE_ID, latestFirmware.version).run()
    }
  }

  // Complete the rollout only when every real board has passed its health checks.
  // Otherwise advance the single canary: when the current canary is now verified
  // (or missing), pick the next pending clock (online first, then any pending).
  if (latestFirmware && otaTarget === latestFirmware.version && otaStatus !== 'failed') {
    const { results: realNodes } = await c.env.DB.prepare(
      "SELECT ota_verified_version FROM clock_nodes WHERE device_id = ? AND id <> 'legacy'",
    ).bind(DEVICE_ID).all<{ ota_verified_version: string | null }>()
    if (
      realNodes.length > 0 &&
      realNodes.every((node) => node.ota_verified_version === latestFirmware.version)
    ) {
      otaStatus = 'done'
      otaTarget = latestFirmware.version
      otaCanary = null
    } else if (otaStatus === 'requested') {
      const canaryStillPending = otaCanary
        ? await c.env.DB.prepare(
            `SELECT id FROM clock_nodes
              WHERE id = ? AND device_id = ? AND id <> 'legacy'
                AND (ota_verified_version IS NULL OR ota_verified_version <> ?)`,
          ).bind(otaCanary, DEVICE_ID, latestFirmware.version).first<{ id: string }>()
        : null
      if (!canaryStillPending?.id) {
        otaCanary = await pickOtaCanary(c.env, latestFirmware.version, now)
      }
    }
  }

  await c.env.DB.prepare(
    `UPDATE devices
        SET firmware = ?, rssi = ?, heap = ?, uptime_s = ?, state = ?, current_text = ?, last_seen_at = ?,
            ota_status = ?, ota_target = ?, ota_canary = ?
      WHERE id = ?`,
  ).bind(firmware, rssi, heap, uptimeS, state, currentText, now, otaStatus, otaTarget, otaCanary, DEVICE_ID).run()

  // 3. Hand out commands this board has not received yet — oldest first.
  //    Every board gets its own copy, so all clocks mirror the same family messages.
  const { results: pending } = await c.env.DB.prepare(
    `SELECT c.id, c.text, c.duration_s, c.repeat_count
       FROM commands c
       LEFT JOIN clock_deliveries d ON d.command_id = c.id AND d.node_id = ?
      WHERE c.device_id = ?
        AND c.created_at >= ?
        AND d.command_id IS NULL
      ORDER BY c.created_at ASC
      LIMIT 3`,
  ).bind(nodeId, DEVICE_ID, nodeCreatedAt).all<{ id: string; text: string; duration_s: number; repeat_count: number }>()

  for (const cmd of pending) {
    await c.env.DB.batch([
      c.env.DB.prepare(
        `INSERT INTO clock_deliveries (command_id, node_id, status, delivered_at, completed_at)
         VALUES (?, ?, 'delivered', ?, NULL)
         ON CONFLICT(command_id, node_id) DO NOTHING`,
      ).bind(cmd.id, nodeId, now),
      c.env.DB.prepare(
        "UPDATE commands SET status = 'delivered', delivered_at = COALESCE(delivered_at, ?) WHERE id = ? AND device_id = ? AND status = 'queued'",
      ).bind(now, cmd.id, DEVICE_ID),
    ])
  }

  // 4. Return the config only when the clock is behind.
  const configRow = await c.env.DB.prepare('SELECT version, data FROM configs WHERE device_id = ?')
    .bind(DEVICE_ID)
    .first<{ version: number; data: string }>()
  const version = configRow?.version ?? 1
  const deviceVersion = asInt(body.configVersion, null, 0, 2_000_000_000)
  const config = deviceVersion === version ? null : parseConfig(configRow?.data)

  // 5. Send the calendar (birthdays + 2027 holidays) only when the clock is behind.
  //    The clock keeps the legacy automatic logic: birthdays first, holidays on other
  //    days, morning weather off on birthdays, manual/cloud messages above all of it.
  const deviceCalendarVersion = asInt(body.calendarVersion, null, 0, 2_000_000_000)
  let calendar: unknown = null
  if (deviceCalendarVersion !== CALENDAR_VERSION) {
    const { results: birthdays } = await c.env.DB.prepare(
      'SELECT name, day, month FROM birthdays ORDER BY month ASC, day ASC',
    ).all<{ name: string; day: number; month: number }>()
    const { results: holidays } = await c.env.DB.prepare(
      'SELECT year, month, day, title, category FROM holidays ORDER BY year ASC, month ASC, day ASC, category ASC',
    ).all<{ year: number; month: number; day: number; title: string; category: string }>()
    calendar = { birthdays, holidays }
  }

  // 5b. Send daily-message schedules only when the clock is behind.
  const scheduleVersion = await getScheduleVersion(c.env)
  const rawScheduleVersion = typeof body.scheduleVersion === 'number' ? body.scheduleVersion : Number(body.scheduleVersion)
  const deviceScheduleVersion = Number.isFinite(rawScheduleVersion) ? rawScheduleVersion : null
  let schedules: unknown = null
  if (deviceScheduleVersion !== scheduleVersion) {
    const { results } = await c.env.DB.prepare(
      `SELECT id, text, hour, minute, days_mask AS daysMask,
              repeat_count AS repeatCount, duration_s AS durationSec
         FROM schedules WHERE device_id = ? AND enabled = 1 ORDER BY hour ASC, minute ASC, created_at ASC`,
    ).bind(DEVICE_ID).all()
    schedules = results
  }

  // 6. Staged OTA: offer the update to only ONE clock at a time. The canary is
  //    the lowest-MAC real board not yet verified on the target. No other board
  //    is offered the update until the canary reports back healthy on the new
  //    firmware (firmware match + state + heap + stable uptime checks above).
  let ota: unknown = null
  if (
    latestFirmware &&
    firmware !== latestFirmware.version &&
    otaStatus === 'requested' &&
    otaTarget === latestFirmware.version &&
    otaCanary === nodeId
  ) {
    ota = {
      version: latestFirmware.version,
      url: new URL(`/firmware/${latestFirmware.file}`, origin).toString(),
      sha256: latestFirmware.sha256,
      size: latestFirmware.size,
      notes: latestFirmware.notes || '',
    }
  }

  return c.json({
    serverTime: now,
    configVersion: version,
    config,
    calendarVersion: CALENDAR_VERSION,
    calendar,
    scheduleVersion,
    schedules,
    commands: pending.map((cmd) => ({
      id: cmd.id,
      type: 'show_message',
      text: cmd.text,
      repeatCount: cmd.repeat_count,
      durationSec: cmd.duration_s,
      priority: 0,
    })),
    ota,
    pollAfterMs: 5000,
  })
})

app.all('/api/*', (c) => c.json({ error: 'Not found.' }, 404))

app.onError((err, c) => {
  console.error('API error:', err)
  return c.json({ error: 'Something went wrong on the server.' }, 500)
})

export default app
