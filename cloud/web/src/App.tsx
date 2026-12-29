import { useCallback, useEffect, useRef, useState } from 'react'
import type { FormEvent, ReactNode } from 'react'
import {
  Badge,
  Button,
  Card,
  CardDescription,
  CardHeader,
  CardTitle,
  Field,
  Heading,
  IconButton,
  Input,
  MayProvider,
  Modal,
  Separator,
  Slider,
  Spinner,
  Switch,
  Text,
  Textarea,
} from '@adit_firdaus/may-ui'
import {
  IoChatbubbleEllipsesOutline,
  IoCloudOfflineOutline,
  IoEyeOutline,
  IoHardwareChipOutline,
  IoMoonOutline,
  IoPaperPlaneOutline,
  IoSettingsOutline,
  IoSunnyOutline,
  IoTimeOutline,
  IoTrashOutline,
  IoWifiOutline,
} from 'react-icons/io5'
import { MatrixPreview } from './MatrixPreview'
import { Management } from './Management'
import { BrandMark, MrpsByline, MrpsCredit } from './brand'

// ---------------------------------------------------------------------------
// Types + API
// ---------------------------------------------------------------------------

type ClockConfig = {
  brightnessDay: number
  brightnessNight: number
  clockFlipX: boolean
  clockFlipY: boolean
  textFlipX: boolean
  textFlipY: boolean
  timezone: string
}

type DeviceInfo = {
  id: string
  name: string
  online: boolean
  lastSeenAt: number | null
  firmware: string | null
  rssi: number | null
  heap: number | null
  uptimeS: number | null
  state: string | null
  currentText: string | null
  otaStatus: string | null
  otaTarget: string | null
  clocksTotal?: number
  clocksOnline?: number
}

type FirmwareInfo = {
  latest: string
  size: number
  notes: string
  builtAt: string | null
}

type Activity = {
  id: string
  text: string
  repeatCount: number
  priority: number
  status: 'queued' | 'delivered' | 'displayed' | 'failed' | string
  createdAt: number
  deliveredAt: number | null
  completedAt: number | null
  memberId: string | null
  memberName: string
}

type ScheduleItem = {
  id: string
  text: string
  hour: number
  minute: number
  daysMask: number
  repeatCount: number
  enabled: boolean
}

type FamilyState = {
  serverTime: number
  device: DeviceInfo
  config: ClockConfig
  configVersion: number
  members: { id: string; name: string }[]
  activity: Activity[]
  queueCount: number
  schedules: ScheduleItem[]
  firmware: FirmwareInfo | null
}

type PendingSend = {
  text: string
  repeatCount: number
  source: 'compose' | 'activity' | 'schedule'
}

class ApiError extends Error {
  status: number
  constructor(message: string, status: number) {
    super(message)
    this.status = status
  }
}

async function api<T>(path: string, options: RequestInit = {}): Promise<T> {
  const headers: Record<string, string> = { ...(options.headers as Record<string, string> | undefined) }
  if (options.body !== undefined) headers['Content-Type'] = 'application/json'
  const res = await fetch(path, { cache: 'no-store', ...options, headers })
  const data = (await res.json().catch(() => ({}))) as T & { error?: string }
  if (!res.ok) throw new ApiError(data.error || `Request failed (${res.status})`, res.status)
  return data
}

// ---------------------------------------------------------------------------
// Constants + small helpers
// ---------------------------------------------------------------------------

const ICON_KEY = 'family-clock-icon'
const ADVANCED_KEY = 'family-clock-advanced'
const THEME_KEY = 'family-clock-theme'
const TIMEZONE = 'Asia/Kolkata'

type Theme = 'light' | 'dark'

function loadTheme(): Theme {
  try {
    return localStorage.getItem(THEME_KEY) === 'dark' ? 'dark' : 'light'
  } catch {
    return 'light'
  }
}

const REPEAT_OPTIONS = [1, 2, 3, 4, 6]
const DEFAULT_REPEAT_COUNT = 2

const SENDER_ICONS = [
  { icon: '🐂', label: 'Bull' },
  { icon: '🐘', label: 'Elephant' },
  { icon: '🦁', label: 'Lion' },
  { icon: '🐯', label: 'Tiger' },
  { icon: '🐼', label: 'Panda' },
  { icon: '🧑', label: 'Human' },
  { icon: '🐶', label: 'Dog' },
  { icon: '🐰', label: 'Rabbit' },
] as const
const DEFAULT_ICON = '🐂'

// Old text names (already in message history) still render as a single icon.
const LEGACY_SENDER_ICONS: Record<string, string> = {
  papa: '🐂',
  mummy: '🐘',
  family: '🧑',
  'khushboo didi': '🦁',
  swati: '🐼',
  manshu: '🐯',
}

function repeatLabel(count: number): string {
  return count === 1 ? '1 time' : `${count} times`
}

function loadLocalIcon(): string {
  try {
    const stored = localStorage.getItem(ICON_KEY)
    if (stored && SENDER_ICONS.some((item) => item.icon === stored)) return stored
  } catch {
    // Private browsing can refuse storage; use default.
  }
  return DEFAULT_ICON
}

function senderIcon(memberName: string): string {
  const name = (memberName || '').trim()
  const emoji = Array.from(name).find((ch) => /\p{Extended_Pictographic}/u.test(ch))
  if (emoji) return emoji
  return LEGACY_SENDER_ICONS[name.toLowerCase()] ?? '🧑'
}

/** New custom names (typed in the confirm dialog) are shown as themselves. */
function customSenderName(memberName: string): string | null {
  const name = (memberName || '').trim()
  if (!name) return null
  if (Array.from(name).some((ch) => /\p{Extended_Pictographic}/u.test(ch))) return null
  if (LEGACY_SENDER_ICONS[name.toLowerCase()]) return null
  return name.slice(0, 24)
}

const STATUS_META: Record<string, { label: string; tone: 'warning' | 'tint' | 'success' | 'danger' }> = {
  queued: { label: 'Queued', tone: 'warning' },
  delivered: { label: 'Sending', tone: 'tint' },
  displayed: { label: 'Displayed', tone: 'success' },
  failed: { label: 'Failed', tone: 'danger' },
}

type DayPreset = 'daily' | 'weekdays' | 'weekends'
const DAY_PRESETS: { value: DayPreset; label: string; mask: number }[] = [
  { value: 'daily', label: 'Every day', mask: 127 },
  { value: 'weekdays', label: 'Weekdays', mask: 62 },
  { value: 'weekends', label: 'Weekends', mask: 65 },
]

function dayMaskLabel(mask: number): string {
  return DAY_PRESETS.find((preset) => preset.mask === mask)?.label ?? 'Custom days'
}

function formatScheduleTime(hour: number, minute: number): string {
  const h12 = hour % 12 || 12
  return `${h12}:${String(minute).padStart(2, '0')} ${hour < 12 ? 'AM' : 'PM'}`
}

function loadAdvanced(): boolean {
  try {
    return localStorage.getItem(ADVANCED_KEY) === '1'
  } catch {
    return false
  }
}

/** Same sanitizer as the firmware / Worker, used for the live draft preview. */
function previewSanitize(value: string): string {
  return value
    .toUpperCase()
    .replace(/[^A-Z0-9 \-.:/()]/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, 120)
}

function formatAgo(timestamp: number, now: number): string {
  const diff = Math.max(0, now - timestamp)
  if (diff < 15_000) return 'Just now'
  if (diff < 60_000) return `${Math.floor(diff / 1000)}s ago`
  if (diff < 3_600_000) return `${Math.floor(diff / 60_000)}m ago`
  if (diff < 86_400_000) return `${Math.floor(diff / 3_600_000)}h ago`
  return `${Math.floor(diff / 86_400_000)}d ago`
}

function istHourNow(nowMs: number): number {
  const parts = new Intl.DateTimeFormat('en-GB', {
    timeZone: TIMEZONE,
    hour: '2-digit',
    hourCycle: 'h23',
  }).formatToParts(new Date(nowMs))
  const hour = parts.find((part) => part.type === 'hour')?.value
  return hour ? Number(hour) % 24 : 12
}

function isNightHour(hour: number): boolean {
  return hour >= 20 || hour < 6
}

// ---------------------------------------------------------------------------
// Small pieces
// ---------------------------------------------------------------------------

function DeviceBadge({ device }: { device: DeviceInfo }) {
  if (device.online) {
    return (
      <Badge tone="success" variant="tinted" dot>
        Online
      </Badge>
    )
  }
  if (device.lastSeenAt) {
    return (
      <Badge tone="warning" variant="tinted" dot>
        Offline
      </Badge>
    )
  }
  return (
    <Badge tone="neutral" variant="tinted" dot>
      Not connected
    </Badge>
  )
}

function Metric({ icon, label, value }: { icon: ReactNode; label: string; value: string }) {
  return (
    <div className="metric">
      <span className="metric__icon" aria-hidden="true">
        {icon}
      </span>
      <div className="metric__copy">
        <span className="metric__label">{label}</span>
        <span className="metric__value">{value}</span>
      </div>
    </div>
  )
}

function SenderBadge({ icon, label, size = 'md' }: { icon?: string; label?: string; size?: 'sm' | 'md' }) {
  return (
    <span
      className={`sender-badge sender-badge--${size}${label ? ' sender-badge--text' : ''}`}
      aria-hidden="true"
    >
      {icon ?? label}
    </span>
  )
}

// ---------------------------------------------------------------------------
// Dashboard — three elements: live preview, send message, family activity
// ---------------------------------------------------------------------------

function Dashboard({
  state,
  onRefresh,
  onPatchConfig,
  settingsNote,
  settingsError,
  theme,
  onToggleTheme,
}: {
  state: FamilyState
  onRefresh: () => Promise<void>
  onPatchConfig: (patch: Partial<ClockConfig>, debounceMs?: number) => void
  settingsNote: string | null
  settingsError: string | null
  theme: Theme
  onToggleTheme: () => void
}) {
  const { device, config, activity } = state
  const schedules = state.schedules ?? []

  const [localIcon, setLocalIcon] = useState<string>(loadLocalIcon)
  const [senderName, setSenderName] = useState('')
  const [advanced, setAdvanced] = useState<boolean>(loadAdvanced)
  const [compose, setCompose] = useState('')
  const [repeats, setRepeats] = useState(DEFAULT_REPEAT_COUNT)
  const [sending, setSending] = useState(false)
  const [sendError, setSendError] = useState<string | null>(null)
  const [sendNote, setSendNote] = useState<string | null>(null)
  const [previewPickId, setPreviewPickId] = useState<string | null>(null)
  const [pendingSend, setPendingSend] = useState<PendingSend | null>(null)

  const [settingsOpen, setSettingsOpen] = useState(false)
  const [otaRequesting, setOtaRequesting] = useState(false)
  const [otaError, setOtaError] = useState<string | null>(null)
  const [otaNote, setOtaNote] = useState<string | null>(null)

  const [schedulesOpen, setSchedulesOpen] = useState(false)
  const [scheduleText, setScheduleText] = useState('')
  const [scheduleTime, setScheduleTime] = useState('07:00')
  const [scheduleDays, setScheduleDays] = useState<DayPreset>('daily')
  const [scheduleRepeats, setScheduleRepeats] = useState(DEFAULT_REPEAT_COUNT)
  const [scheduleSaving, setScheduleSaving] = useState(false)
  const [scheduleError, setScheduleError] = useState<string | null>(null)
  const [scheduleNote, setScheduleNote] = useState<string | null>(null)

  const noteTimer = useRef<number | null>(null)
  useEffect(() => {
    return () => {
      if (noteTimer.current) window.clearTimeout(noteTimer.current)
    }
  }, [])

  const now = state.serverTime
  const latestFirmware = state.firmware
  const updateAvailable = !!latestFirmware && device.firmware !== latestFirmware.latest
  const activeActivity = activity.find((item) => item.status === 'queued' || item.status === 'delivered') ?? null
  const selectedActivity = previewPickId ? activity.find((item) => item.id === previewPickId) ?? null : null
  const draftPreview = previewSanitize(compose)

  // Live preview priority: typed draft → tapped activity → active queue item → clock face.
  let previewText: string | null = null
  let previewLabel = 'Live clock preview'
  let previewHint = 'Tap a message below to replay it.'
  if (draftPreview) {
    previewText = draftPreview
    previewLabel = 'Previewing your message'
    previewHint = 'This is how it will scroll on the clock.'
  } else if (selectedActivity) {
    previewText = selectedActivity.text
    previewLabel = `Replay · ${selectedActivity.memberName}`
    previewHint = 'Tap it again to go back to the live view.'
  } else if (activeActivity) {
    previewText = activeActivity.text
    previewLabel = activeActivity.status === 'delivered' ? 'Showing on the clock' : 'Queued for the clock'
    previewHint = 'Tap a message below to replay it.'
  }

  function selectAvatar(icon: string) {
    setLocalIcon(icon)
    setSenderName('')
    try {
      localStorage.setItem(ICON_KEY, icon)
    } catch {
      // Private browsing can refuse storage; apply for this session anyway.
    }
  }

  function changeAdvanced(next: boolean) {
    setAdvanced(next)
    try {
      localStorage.setItem(ADVANCED_KEY, next ? '1' : '0')
    } catch {
      // Session-only when storage is unavailable.
    }
  }

  /** Step 1: open the review dialog. Nothing is sent until the user confirms. */
  function requestSend(rawText: string, repeatCount = repeats, source: PendingSend['source'] = 'compose') {
    const text = rawText.trim()
    if (!text || sending) {
      if (!text) setSendError('Write a short message first.')
      return
    }
    setSendError(null)
    setSendNote(null)
    setPendingSend({ text, repeatCount, source })
  }

  function closeReview() {
    if (sending) return
    setPendingSend(null)
    setSendError(null)
  }

  /** Step 2: only called from the review dialog's Confirm & send button. */
  async function confirmSend() {
    const pending = pendingSend
    if (!pending || sending) return
    setSending(true)
    setSendError(null)
    if (noteTimer.current) window.clearTimeout(noteTimer.current)
    try {
      const res = await api<{ command: Activity }>('/api/family/messages', {
        method: 'POST',
        body: JSON.stringify({
          text: pending.text,
          repeatCount: pending.repeatCount,
          sender: senderName.trim() || localIcon,
        }),
      })
      if (pending.source === 'compose') setCompose('')
      setPreviewPickId(null)
      setPendingSend(null)
      await onRefresh()
      setSendNote(`Added “${res.command.text}” to the clock queue.`)
      noteTimer.current = window.setTimeout(() => setSendNote(null), 4500)
    } catch (err) {
      setSendError(err instanceof Error ? err.message : 'Could not add the message.')
    } finally {
      setSending(false)
    }
  }

  async function requestOtaUpdate() {
    if (otaRequesting) return
    setOtaRequesting(true)
    setOtaError(null)
    setOtaNote(null)
    try {
      const res = await api<{ ok: boolean; message?: string }>('/api/family/firmware/update', {
        method: 'POST',
        body: JSON.stringify({}),
      })
      await onRefresh()
      setOtaNote(res.message || 'Update requested.')
    } catch (err) {
      setOtaError(err instanceof Error ? err.message : 'Could not request the update.')
    } finally {
      setOtaRequesting(false)
    }
  }

  function openSchedules() {
    setScheduleError(null)
    setScheduleNote(null)
    setSchedulesOpen(true)
  }

  async function addSchedule(event: FormEvent) {
    event.preventDefault()
    if (scheduleSaving) return
    const text = scheduleText.trim()
    const [hourText, minuteText] = scheduleTime.split(':')
    const hour = Number(hourText)
    const minute = Number(minuteText)
    if (!text || !Number.isInteger(hour) || !Number.isInteger(minute)) {
      setScheduleError('Add a message and pick a time.')
      return
    }
    const preset = DAY_PRESETS.find((item) => item.value === scheduleDays) ?? DAY_PRESETS[0]
    setScheduleSaving(true)
    setScheduleError(null)
    setScheduleNote(null)
    try {
      await api('/api/family/schedules', {
        method: 'POST',
        body: JSON.stringify({
          text,
          hour,
          minute,
          daysMask: preset.mask,
          repeatCount: scheduleRepeats,
        }),
      })
      setScheduleText('')
      await onRefresh()
      setScheduleNote('Daily message added.')
    } catch (err) {
      setScheduleError(err instanceof Error ? err.message : 'Could not add the daily message.')
    } finally {
      setScheduleSaving(false)
    }
  }

  async function toggleSchedule(item: ScheduleItem, enabled: boolean) {
    setScheduleError(null)
    try {
      await api(`/api/family/schedules/${item.id}`, {
        method: 'PATCH',
        body: JSON.stringify({ enabled }),
      })
      await onRefresh()
    } catch (err) {
      setScheduleError(err instanceof Error ? err.message : 'Could not update the daily message.')
    }
  }

  async function deleteSchedule(item: ScheduleItem) {
    setScheduleError(null)
    try {
      await api(`/api/family/schedules/${item.id}`, { method: 'DELETE' })
      await onRefresh()
    } catch (err) {
      setScheduleError(err instanceof Error ? err.message : 'Could not delete the daily message.')
    }
  }

  const nightNow = isNightHour(istHourNow(now))
  const clocksLine = device.clocksTotal
    ? ` ${device.clocksOnline ?? 0}/${device.clocksTotal} ${device.clocksTotal === 1 ? 'clock' : 'clocks'} online.`
    : ''
  const statusLine = device.online
    ? `Syncing every 5 seconds.${clocksLine}`
    : device.lastSeenAt
      ? 'Offline — messages wait safely in the queue until it reconnects.'
      : 'Waiting for the first clock sync. Messages wait safely in the queue.'

  return (
    <div className="page-shell">
      <header className="topbar">
        <div className="topbar__brand">
          <BrandMark />
          <div className="brand-copy">
            <Heading level={1} size="title-2">
              Family Clock
            </Heading>
            <MrpsByline />
          </div>
        </div>
        <div className="topbar__actions">
          <IconButton
            aria-label={theme === 'dark' ? 'Switch to light mode' : 'Switch to dark mode'}
            title={theme === 'dark' ? 'Switch to light mode' : 'Switch to dark mode'}
            variant="plain"
            tone="neutral"
            className="theme-toggle"
            onClick={onToggleTheme}
          >
            <span key={theme} className="theme-toggle__icon" aria-hidden="true">
              {theme === 'dark' ? <IoMoonOutline /> : <IoSunnyOutline />}
            </span>
          </IconButton>
          <Button
            variant="gray"
            size="sm"
            leadingIcon={<IoSettingsOutline />}
            onClick={() => setSettingsOpen(true)}
          >
            Settings
          </Button>
        </div>
      </header>

      <main className="dashboard-stack">
        <div className="hero-grid">
          {/* ---------------------------------------------- 1 · live preview */}
          <Card padding="lg" className="clock-card">
            <CardHeader accessory={advanced ? <DeviceBadge device={device} /> : undefined}>
              <CardTitle as="h2">{device.name}</CardTitle>
              {advanced && <CardDescription>{statusLine}</CardDescription>}
            </CardHeader>

            <div className="led-panel">
              <div className="led-panel__top">
                <span className="led-live">
                  <span className="led-live__dot" />
                  Live preview
                </span>
                <span className="led-panel__spec">32 × 8 · MAX7219</span>
              </div>
              <MatrixPreview text={previewText} timezone={config.timezone} />
            </div>

            <div className="preview-caption">
              <div className="preview-caption__main">
                <span className="preview-caption__dot" aria-hidden="true" />
                <Text variant="subheadline" weight="semibold" as="span">
                  {previewLabel}
                </Text>
              </div>
              {previewHint && (
                <Text variant="footnote" tone="tertiary" as="span">
                  {previewHint}
                </Text>
              )}
            </div>

            {!advanced && !device.online && (
              <Text variant="footnote" tone="tertiary">
                The clock is offline right now. Messages stay safely queued and appear when it reconnects.
              </Text>
            )}

            {advanced && (
              <div className="metrics">
                <Metric
                  icon={device.online ? <IoWifiOutline /> : <IoCloudOfflineOutline />}
                  label="Wi-Fi"
                  value={device.rssi !== null ? `${device.rssi} dBm` : '—'}
                />
                <Metric
                  icon={<IoTimeOutline />}
                  label="Last sync"
                  value={device.lastSeenAt ? formatAgo(device.lastSeenAt, now) : 'Never'}
                />
                <Metric
                  icon={<IoHardwareChipOutline />}
                  label="Firmware"
                  value={device.firmware || '—'}
                />
              </div>
            )}
          </Card>

          {/* ---------------------------------------------- 2 · send message */}
          <Card padding="lg" className="compose-card">
            <CardHeader
              accessory={
                <Button variant="plain" size="sm" leadingIcon={<IoTimeOutline />} onClick={openSchedules}>
                  Schedule
                </Button>
              }
            >
              <CardTitle as="h2">Send a message</CardTitle>
              <CardDescription>Preview it first. Nothing sends until you confirm.</CardDescription>
            </CardHeader>

            <Field label="Message">
              <Textarea
                fullWidth
                rows={2}
                maxLength={120}
                resize="none"
                placeholder="Type something for the clock…"
                value={compose}
                onChange={(event) => {
                  setCompose(event.target.value)
                  setSendError(null)
                  setSendNote(null)
                }}
              />
            </Field>

            <div className="compose-options">
              <div className="repeat-row">
                <Text variant="footnote" tone="secondary" weight="semibold" as="span">
                  Repeat
                </Text>
                <div className="repeat-options" role="group" aria-label="Repeat count">
                  {REPEAT_OPTIONS.map((count) => (
                    <Button
                      key={count}
                      size="sm"
                      variant={repeats === count ? 'tinted' : 'gray'}
                      aria-pressed={repeats === count}
                      aria-label={repeatLabel(count)}
                      onClick={() => setRepeats(count)}
                    >
                      {count}×
                    </Button>
                  ))}
                </div>
              </div>
            </div>

            <div className="compose-actions">
              <Button
                pill
                fullWidth
                size="lg"
                leadingIcon={<IoEyeOutline />}
                disabled={!compose.trim() || sending}
                onClick={() => requestSend(compose, repeats, 'compose')}
              >
                Preview &amp; send
              </Button>
              {(sendError || sendNote) && (
                <Text variant="footnote" tone={sendError ? 'danger' : 'success'} role="status">
                  {sendError || sendNote}
                </Text>
              )}
            </div>
          </Card>
        </div>

        {/* ------------------------------------------------- 3 · activity */}
        <Card padding="lg" className="activity-card">
          <CardHeader>
            <CardTitle as="h2">Family activity</CardTitle>
            <CardDescription>
              {state.queueCount > 0
                ? `${state.queueCount} ${state.queueCount === 1 ? 'message' : 'messages'} waiting for the clock.`
                : 'Latest 10 messages. Tap one to replay it above.'}
            </CardDescription>
          </CardHeader>

          {activity.length === 0 ? (
            <div className="empty-state">
              <span className="empty-state__icon" aria-hidden="true">
                <IoChatbubbleEllipsesOutline />
              </span>
              <Text variant="headline" weight="semibold">
                No messages yet
              </Text>
              <Text variant="subheadline" tone="secondary" align="center">
                Send the first message and it will appear here with its delivery status.
              </Text>
            </div>
          ) : (
            <>
              <div className="activity-list">
                {activity.map((item) => {
                  const meta = STATUS_META[item.status] ?? { label: item.status, tone: 'neutral' as const }
                  const isSelected = previewPickId === item.id
                  return (
                    <button
                      key={item.id}
                      type="button"
                      className={`activity-row${isSelected ? ' is-selected' : ''}`}
                      onClick={() => setPreviewPickId((prev) => (prev === item.id ? null : item.id))}
                      aria-pressed={isSelected}
                    >
                      {customSenderName(item.memberName) ? (
                        <SenderBadge label={customSenderName(item.memberName)!.charAt(0).toUpperCase()} />
                      ) : (
                        <SenderBadge icon={senderIcon(item.memberName)} />
                      )}
                      <span className="activity-row__body">
                        <span className="activity-row__head">
                          {customSenderName(item.memberName) && (
                            <Text variant="subheadline" weight="semibold" as="span">
                              {customSenderName(item.memberName)}
                            </Text>
                          )}
                          <Text variant="caption-2" tone="tertiary" as="span">
                            {formatAgo(item.createdAt, now)}
                            {advanced ? ` · ${repeatLabel(item.repeatCount)}` : ''}
                          </Text>
                        </span>
                        <Text variant="body" as="span" className="activity-row__text">
                          {item.text}
                        </Text>
                      </span>
                      <span className="activity-row__status">
                        <Badge tone={meta.tone} variant="tinted" dot>
                          {meta.label}
                        </Badge>
                      </span>
                    </button>
                  )
                })}
              </div>
            </>
          )}
        </Card>
      </main>

      <footer className="page-footer">
        <MrpsCredit />
        <span className="page-footer__sep" aria-hidden="true">
          ·
        </span>
        <span className="page-footer__note">
          <Text variant="caption-2" tone="tertiary" as="span">
            Free plan only · No card required
          </Text>
        </span>
      </footer>

      {/* ------------------------------------------------ daily messages modal */}
      <Modal
        open={schedulesOpen}
        onClose={() => setSchedulesOpen(false)}
        title="Daily messages"
        description="These appear automatically at the chosen IST time — every day, on weekdays or on weekends. They keep working even when the cloud is offline."
        size="md"
        footer={<Button onClick={() => setSchedulesOpen(false)}>Done</Button>}
      >
        <div className="schedule-modal">
          {schedules.length === 0 ? (
            <Text variant="subheadline" tone="secondary">
              No daily messages yet. Add one like “GOOD MORNING” at 7:00 AM or “GOOD NIGHT” at 10:00 PM.
            </Text>
          ) : (
            <div className="schedule-list">
              {schedules.map((item) => (
                <div key={item.id} className={`schedule-row${item.enabled ? '' : ' is-off'}`}>
                  <span className="schedule-row__time">{formatScheduleTime(item.hour, item.minute)}</span>
                  <div className="schedule-row__body">
                    <Text variant="subheadline" weight="semibold" as="span">
                      {item.text}
                    </Text>
                    <Text variant="caption-2" tone="tertiary" as="span">
                      {dayMaskLabel(item.daysMask)} · {repeatLabel(item.repeatCount)}
                    </Text>
                  </div>
                  <Switch
                    size="sm"
                    checked={item.enabled}
                    aria-label={`Enable ${item.text}`}
                    onCheckedChange={(checked) => void toggleSchedule(item, checked)}
                  />
                  <IconButton
                    aria-label={`Delete ${item.text}`}
                    variant="plain"
                    tone="danger"
                    size="sm"
                    onClick={() => void deleteSchedule(item)}
                  >
                    <IoTrashOutline />
                  </IconButton>
                </div>
              ))}
            </div>
          )}

          <Separator />

          <form className="schedule-form" onSubmit={addSchedule}>
            <Field label="Message">
              <Input
                fullWidth
                value={scheduleText}
                maxLength={120}
                placeholder="GOOD NIGHT"
                onChange={(event) => setScheduleText(event.target.value)}
              />
            </Field>
            <div className="schedule-form__row">
              <Field label="Time (IST)" className="schedule-time-field">
                <Input
                  type="time"
                  value={scheduleTime}
                  onChange={(event) => setScheduleTime(event.target.value)}
                />
              </Field>
              <div className="schedule-days">
                <Text variant="footnote" tone="secondary" weight="semibold">
                  Days
                </Text>
                <div className="schedule-days__options" role="group" aria-label="Days">
                  {DAY_PRESETS.map((preset) => (
                    <Button
                      key={preset.value}
                      type="button"
                      size="sm"
                      variant={scheduleDays === preset.value ? 'tinted' : 'gray'}
                      aria-pressed={scheduleDays === preset.value}
                      onClick={() => setScheduleDays(preset.value)}
                    >
                      {preset.label}
                    </Button>
                  ))}
                </div>
              </div>
              <div className="schedule-days">
                <Text variant="footnote" tone="secondary" weight="semibold">
                  Times
                </Text>
                <div className="schedule-days__options" role="group" aria-label="Times">
                  {REPEAT_OPTIONS.map((count) => (
                    <Button
                      key={count}
                      type="button"
                      size="sm"
                      variant={scheduleRepeats === count ? 'tinted' : 'gray'}
                      aria-pressed={scheduleRepeats === count}
                      aria-label={repeatLabel(count)}
                      onClick={() => setScheduleRepeats(count)}
                    >
                      {count}×
                    </Button>
                  ))}
                </div>
              </div>
            </div>
            <Button
              type="submit"
              pill
              fullWidth
              loading={scheduleSaving}
              disabled={!scheduleText.trim() || scheduleSaving}
            >
              Add daily message
            </Button>
            {(scheduleError || scheduleNote) && (
              <Text variant="footnote" tone={scheduleError ? 'danger' : 'success'} role="status">
                {scheduleError || scheduleNote}
              </Text>
            )}
          </form>
        </div>
      </Modal>

      {/* ------------------------------------------------ settings modal */}
      <Modal
        open={settingsOpen}
        onClose={() => setSettingsOpen(false)}
        title="Clock settings"
        description="Changes save automatically and apply on the next clock sync."
        size="md"
        footer={<Button onClick={() => setSettingsOpen(false)}>Done</Button>}
      >
        <div className="modal-settings">
          <div className="settings-block">
            <div className="setting-slider">
              <Text variant="subheadline" weight="semibold" as="span">
                Day brightness
              </Text>
              <Slider
                aria-label="Day brightness"
                min={0}
                max={15}
                step={1}
                value={config.brightnessDay}
                showValue
                formatValue={(value) => `${value}/15`}
                leading={<IoSunnyOutline />}
                onValueChange={(value) => onPatchConfig({ brightnessDay: Math.round(value) }, 300)}
              />
            </div>
            <div className="setting-slider">
              <Text variant="subheadline" weight="semibold" as="span">
                Night brightness
              </Text>
              <Slider
                aria-label="Night brightness"
                min={0}
                max={15}
                step={1}
                value={config.brightnessNight}
                showValue
                formatValue={(value) => `${value}/15`}
                leading={<IoMoonOutline />}
                onValueChange={(value) => onPatchConfig({ brightnessNight: Math.round(value) }, 300)}
              />
            </div>
            <Text variant="footnote" tone="tertiary">
              Automatic by IST time: 06:00–20:00 uses day level, 20:00–06:00 uses night level.
              {nightNow
                ? ` Night mode is active now (${config.brightnessNight}/15).`
                : ` Day mode is active now (${config.brightnessDay}/15).`}
            </Text>
          </div>

          <Separator />

          <div className="settings-switches">
            <Switch
              size="sm"
              checked={config.clockFlipY}
              onCheckedChange={(checked) => onPatchConfig({ clockFlipY: checked }, 50)}
              description="Use if the time reads upside down."
            >
              Flip clock vertically
            </Switch>
            <Switch
              size="sm"
              checked={config.clockFlipX}
              onCheckedChange={(checked) => onPatchConfig({ clockFlipX: checked }, 50)}
            >
              Flip clock horizontally
            </Switch>
            <Switch
              size="sm"
              checked={config.textFlipY}
              onCheckedChange={(checked) => onPatchConfig({ textFlipY: checked }, 50)}
            >
              Flip scrolling text vertically
            </Switch>
            <Switch
              size="sm"
              checked={config.textFlipX}
              onCheckedChange={(checked) => onPatchConfig({ textFlipX: checked }, 50)}
            >
              Flip scrolling text horizontally
            </Switch>
          </div>

          <Separator />

          <Switch
            size="sm"
            checked={advanced}
            onCheckedChange={changeAdvanced}
            description="Show Wi-Fi, sync, firmware and update controls on the dashboard."
          >
            Advanced mode
          </Switch>

          {advanced && latestFirmware && (
            <>
              <Separator />
              <div className="firmware-block">
                <div className="firmware-head">
                  <Text variant="subheadline" weight="semibold" as="span">
                    Firmware update
                  </Text>
                  {updateAvailable ? (
                    <Badge tone="warning" variant="tinted" dot>
                      Update available
                    </Badge>
                  ) : (
                    <Badge tone="success" variant="tinted" dot>
                      Up to date
                    </Badge>
                  )}
                </div>
                <div className="firmware-versions">
                  <Text variant="footnote" tone="secondary" as="span">
                    Clock: {device.firmware || 'unknown'}
                  </Text>
                  <Text variant="footnote" tone="secondary" as="span">
                    Latest: {latestFirmware.latest}
                  </Text>
                </div>
                {latestFirmware.notes && (
                  <Text variant="footnote" tone="tertiary">
                    {latestFirmware.notes}
                  </Text>
                )}
                {updateAvailable ? (
                  <>
                    <Button
                      size="sm"
                      fullWidth
                      variant={device.otaStatus === 'requested' ? 'gray' : 'tinted'}
                      loading={otaRequesting}
                      disabled={otaRequesting || device.otaStatus === 'requested' || !device.online}
                      onClick={() => void requestOtaUpdate()}
                    >
                      {device.otaStatus === 'requested'
                        ? 'Update requested — waiting for clocks…'
                        : device.otaStatus === 'failed'
                          ? 'Retry update'
                          : 'Update clock'}
                    </Button>
                    {device.otaStatus === 'requested' && (
                      <Text variant="caption-1" tone="tertiary">
                        Every clock downloads, verifies and flashes the firmware, then restarts automatically.
                      </Text>
                    )}
                    {device.otaStatus === 'failed' && (
                      <Text variant="caption-1" tone="danger">
                        The last update attempt failed. Retry when the clocks are online.
                      </Text>
                    )}
                    {!device.online && device.otaStatus !== 'requested' && (
                      <Text variant="caption-1" tone="tertiary">
                        A clock must be online to install an update.
                      </Text>
                    )}
                    {otaNote && !otaError && (
                      <Text variant="footnote" tone="success" role="status">
                        {otaNote}
                      </Text>
                    )}
                    {otaError && (
                      <Text variant="footnote" tone="danger" role="alert">
                        {otaError}
                      </Text>
                    )}
                  </>
                ) : (
                  <Text variant="caption-1" tone="tertiary">
                    The clock is running the latest published firmware.
                  </Text>
                )}
              </div>
            </>
          )}

          {(settingsNote || settingsError) && (
            <Text variant="footnote" tone={settingsError ? 'danger' : 'tertiary'} role="status">
              {settingsError || settingsNote}
            </Text>
          )}
        </div>
      </Modal>

      {/* ------------------------------------------------ review + confirm modal */}
      <Modal
        open={pendingSend !== null}
        onClose={closeReview}
        title="Send this message?"
        description="Preview it once, then confirm."
        size="md"
        footer={
          <>
            <Button variant="gray" onClick={closeReview} disabled={sending}>
              {pendingSend?.source === 'compose' ? 'Keep editing' : 'Cancel'}
            </Button>
            <Button
              onClick={() => void confirmSend()}
              loading={sending}
              disabled={sending || !pendingSend}
              leadingIcon={<IoPaperPlaneOutline />}
            >
              Confirm &amp; send
            </Button>
          </>
        }
      >
        {pendingSend && (
          <div className="review-body">
            <div className="led-panel review-panel">
              <div className="led-panel__top">
                <span className="led-live">
                  <span className="led-live__dot" />
                  Preview
                </span>
                <span className="led-panel__spec">32 × 8 · MAX7219</span>
              </div>
              <MatrixPreview text={pendingSend.text} timezone={config.timezone} />
            </div>
            <div className="review-summary">
              <Text variant="headline" weight="semibold" as="span">
                {pendingSend.text}
              </Text>
              <span className="review-meta">
                {senderName.trim() ? (
                  <SenderBadge label={senderName.trim().charAt(0).toUpperCase()} size="sm" />
                ) : (
                  <SenderBadge icon={localIcon} size="sm" />
                )}
                <Text variant="footnote" tone="secondary" as="span">
                  {repeatLabel(pendingSend.repeatCount)} · appears in the order sent
                </Text>
              </span>
              <div className="confirm-sender">
                <Text variant="footnote" tone="secondary" weight="semibold" as="span">
                  Send as
                </Text>
                <div className="avatar-list" role="group" aria-label="Send as avatar">
                  {SENDER_ICONS.map((item) => {
                    const selected = !senderName.trim() && localIcon === item.icon
                    return (
                      <button
                        key={item.icon}
                        type="button"
                        className={`avatar-option${selected ? ' is-selected' : ''}`}
                        aria-label={item.label}
                        aria-pressed={selected}
                        onClick={() => selectAvatar(item.icon)}
                      >
                        <span aria-hidden="true">{item.icon}</span>
                      </button>
                    )
                  })}
                </div>
                <Input
                  fullWidth
                  value={senderName}
                  maxLength={24}
                  placeholder="Or type your name (optional)"
                  aria-label="Or send with your name"
                  onChange={(event) => setSenderName(event.target.value)}
                />
              </div>
              {sendError && (
                <Text variant="footnote" tone="danger" role="alert">
                  {sendError}
                </Text>
              )}
            </div>
          </div>
        )}
      </Modal>
    </div>
  )
}

// ---------------------------------------------------------------------------
// Root
// ---------------------------------------------------------------------------

function LoadingScreen({ label }: { label: string }) {
  return (
    <div className="loading-page">
      <BrandMark size={52} />
      <Spinner size="md" label={label} />
      <Text variant="subheadline" tone="secondary">
        {label}
      </Text>
      <MrpsCredit />
    </div>
  )
}

function Root({ theme, onToggleTheme }: { theme: Theme; onToggleTheme: () => void }) {
  const [state, setState] = useState<FamilyState | null>(null)
  const [loadError, setLoadError] = useState<string | null>(null)
  const [settingsNote, setSettingsNote] = useState<string | null>(null)
  const [settingsError, setSettingsError] = useState<string | null>(null)

  const stateRef = useRef<FamilyState | null>(null)
  const saveTimer = useRef<number | null>(null)
  const pendingConfig = useRef<ClockConfig | null>(null)
  const noteTimer = useRef<number | null>(null)

  useEffect(() => {
    return () => {
      if (saveTimer.current) window.clearTimeout(saveTimer.current)
      if (noteTimer.current) window.clearTimeout(noteTimer.current)
    }
  }, [])

  const refresh = useCallback(async () => {
    try {
      const next = await api<FamilyState>('/api/family/state')
      // Do not overwrite an optimistic config edit that has not been saved yet.
      if (pendingConfig.current) next.config = pendingConfig.current
      stateRef.current = next
      setState(next)
      setLoadError(null)
    } catch (err) {
      if (!stateRef.current) {
        setLoadError(err instanceof Error ? err.message : 'Could not reach the clock.')
      }
    }
  }, [])

  useEffect(() => {
    let cancelled = false
    const tick = () => {
      if (!cancelled && !document.hidden) void refresh()
    }
    void refresh()
    const timer = window.setInterval(tick, 5000)
    document.addEventListener('visibilitychange', tick)
    return () => {
      cancelled = true
      window.clearInterval(timer)
      document.removeEventListener('visibilitychange', tick)
    }
  }, [refresh])

  const patchConfig = useCallback((patch: Partial<ClockConfig>, debounceMs = 250) => {
    const current = stateRef.current
    if (!current) return
    const nextConfig = { ...(pendingConfig.current ?? current.config), ...patch }
    pendingConfig.current = nextConfig
    const optimistic = { ...current, config: nextConfig }
    stateRef.current = optimistic
    setState(optimistic)
    setSettingsError(null)
    setSettingsNote('Saving…')
    if (noteTimer.current) window.clearTimeout(noteTimer.current)
    if (saveTimer.current) window.clearTimeout(saveTimer.current)

    saveTimer.current = window.setTimeout(async () => {
      const payload = pendingConfig.current
      if (!payload) return
      try {
        const res = await api<{ config: ClockConfig; configVersion: number }>('/api/family/config', {
          method: 'POST',
          body: JSON.stringify(payload),
        })
        if (pendingConfig.current === payload) {
          pendingConfig.current = null
          setState((prev) => {
            if (!prev) return prev
            const next = { ...prev, config: res.config, configVersion: res.configVersion }
            stateRef.current = next
            return next
          })
          setSettingsNote('Saved · clock picks it up on next sync')
          noteTimer.current = window.setTimeout(() => setSettingsNote(null), 3500)
        }
      } catch (err) {
        pendingConfig.current = null
        setSettingsNote(null)
        setSettingsError(err instanceof Error ? err.message : 'Could not save settings.')
        await refresh()
      }
    }, debounceMs)
  }, [refresh])

  if (!state && loadError) {
    return (
      <div className="loading-page">
        <BrandMark size={52} />
        <Text variant="headline" weight="semibold">
          The clock is out of reach
        </Text>
        <Text variant="subheadline" tone="secondary" align="center">
          {loadError}
        </Text>
        <Button pill onClick={() => void refresh()}>
          Try again
        </Button>
        <MrpsCredit />
      </div>
    )
  }

  if (!state) return <LoadingScreen label="Opening the family clock…" />

  return (
    <Dashboard
      state={state}
      onRefresh={refresh}
      onPatchConfig={patchConfig}
      settingsNote={settingsNote}
      settingsError={settingsError}
      theme={theme}
      onToggleTheme={onToggleTheme}
    />
  )
}

export default function App() {
  const [theme, setTheme] = useState<Theme>(loadTheme)

  useEffect(() => {
    const root = document.documentElement
    root.setAttribute('data-may-theme', theme)
    root.style.colorScheme = theme
    const meta = document.querySelector('meta[name="theme-color"]')
    if (meta) meta.setAttribute('content', theme === 'dark' ? '#000000' : '#f2f2f7')
    try {
      localStorage.setItem(THEME_KEY, theme)
    } catch {
      // Session-only when storage is unavailable.
    }
  }, [theme])

  const toggleTheme = () => setTheme((current) => (current === 'dark' ? 'light' : 'dark'))
  const path = typeof window !== 'undefined' ? window.location.pathname.replace(/\/+$/, '') || '/' : '/'
  const isManagement = path === '/manage' || path === '/admin'

  return (
    <MayProvider theme={theme}>
      {isManagement ? (
        <Management theme={theme} onToggleTheme={toggleTheme} />
      ) : (
        <Root theme={theme} onToggleTheme={toggleTheme} />
      )}
    </MayProvider>
  )
}
