import { useCallback, useEffect, useRef, useState } from 'react'
import type { ReactNode } from 'react'
import {
  Avatar,
  AvatarGroup,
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
  IoCalendarOutline,
  IoChatbubbleEllipsesOutline,
  IoCheckmarkCircle,
  IoChevronDownOutline,
  IoCloudOfflineOutline,
  IoEyeOutline,
  IoGiftOutline,
  IoHardwareChipOutline,
  IoMoonOutline,
  IoPaperPlaneOutline,
  IoSettingsOutline,
  IoSunnyOutline,
  IoTimeOutline,
  IoWifiOutline,
} from 'react-icons/io5'
import { MatrixPreview } from './MatrixPreview'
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
  durationSec: number
  priority: number
  status: 'queued' | 'delivered' | 'displayed' | 'failed' | string
  createdAt: number
  deliveredAt: number | null
  completedAt: number | null
  memberId: string | null
  memberName: string
}

type Birthday = {
  id: string
  name: string
  day: number
  month: number
}

type HolidayCategory = 'public' | 'executive' | 'bank'

type Holiday = {
  id: string
  year: number
  month: number
  day: number
  title: string
  category: HolidayCategory | string
}

type PendingSend = {
  text: string
  durationSec: number
  urgent: boolean
  source: 'compose' | 'quick' | 'birthday' | 'holiday'
}

type FamilyState = {
  serverTime: number
  family: { id: string; name: string }
  device: DeviceInfo
  config: ClockConfig
  configVersion: number
  members: { id: string; name: string }[]
  activity: Activity[]
  queueCount: number
  quickStatuses: { label: string; text: string }[]
  birthdays: Birthday[]
  holidays: Holiday[]
  firmware: FirmwareInfo | null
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
// Constants + small presentation helpers
// ---------------------------------------------------------------------------

const NAME_KEY = 'family-clock-name'
const TIMEZONE = 'Asia/Kolkata'

const DURATIONS = [
  { value: 15, label: '15 sec' },
  { value: 30, label: '30 sec' },
  { value: 60, label: '60 sec' },
]

const STATUS_META: Record<string, { label: string; tone: 'warning' | 'tint' | 'success' | 'danger' }> = {
  queued: { label: 'Queued', tone: 'warning' },
  delivered: { label: 'Sending', tone: 'tint' },
  displayed: { label: 'Displayed', tone: 'success' },
  failed: { label: 'Failed', tone: 'danger' },
}

const MONTHS = [
  'January', 'February', 'March', 'April', 'May', 'June',
  'July', 'August', 'September', 'October', 'November', 'December',
]

const MONTHS_SHORT = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec']
const WEEKDAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday']

const HOLIDAY_LABEL: Record<string, string> = {
  public: 'Public',
  bank: 'Bank',
  executive: 'Executive',
}

const HOLIDAY_TONE: Record<string, 'tint' | 'warning' | 'neutral'> = {
  public: 'tint',
  bank: 'warning',
  executive: 'neutral',
}

const HOLIDAY_FILTERS: { value: 'all' | HolidayCategory; label: string }[] = [
  { value: 'all', label: 'All' },
  { value: 'public', label: 'Public' },
  { value: 'bank', label: 'Bank' },
  { value: 'executive', label: 'Executive' },
]

function weekdayName(month: number, day: number, year: number): string {
  return WEEKDAYS[new Date(Date.UTC(year, month - 1, day)).getUTCDay()] ?? ''
}

function daysUntilDate(nowMs: number, year: number, month: number, day: number): number {
  const today = istCalendarDate(nowMs)
  const todayUtc = Date.UTC(today.year, today.month - 1, today.day)
  return Math.round((Date.UTC(year, month - 1, day) - todayUtc) / 86_400_000)
}

function loadLocalName(): string {
  try {
    return localStorage.getItem(NAME_KEY)?.trim() || 'Family'
  } catch {
    return 'Family'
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

function istCalendarDate(nowMs: number): { year: number; month: number; day: number } {
  const parts = new Intl.DateTimeFormat('en-CA', {
    timeZone: TIMEZONE,
    year: 'numeric',
    month: '2-digit',
    day: '2-digit',
  }).formatToParts(new Date(nowMs))
  let year = 2026
  let month = 1
  let day = 1
  for (const part of parts) {
    if (part.type === 'year') year = Number(part.value)
    if (part.type === 'month') month = Number(part.value)
    if (part.type === 'day') day = Number(part.value)
  }
  return { year, month, day }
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

type UpcomingBirthday = Birthday & { daysUntil: number; isToday: boolean; isNext: boolean; dateLabel: string }

function upcomingBirthdays(birthdays: Birthday[], nowMs: number): UpcomingBirthday[] {
  const today = istCalendarDate(nowMs)
  const todayUtc = Date.UTC(today.year, today.month - 1, today.day)
  const list = birthdays
    .map((birthday) => {
      let target = Date.UTC(today.year, birthday.month - 1, birthday.day)
      if (target < todayUtc) target = Date.UTC(today.year + 1, birthday.month - 1, birthday.day)
      const daysUntil = Math.round((target - todayUtc) / 86_400_000)
      return {
        ...birthday,
        daysUntil,
        isToday: daysUntil === 0,
        isNext: false,
        dateLabel: `${birthday.day} ${MONTHS[birthday.month - 1] ?? ''}`,
      }
    })
    .sort((a, b) => a.daysUntil - b.daysUntil)
  if (list.length > 0 && !list[0].isToday) list[0].isNext = true
  return list
}

function daysLabel(daysUntil: number): string {
  if (daysUntil === 0) return 'Today'
  if (daysUntil === 1) return 'Tomorrow'
  return `in ${daysUntil} days`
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
      Waiting for clock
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

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------

function Dashboard({
  state,
  onRefresh,
  onPatchConfig,
  settingsNote,
  settingsError,
}: {
  state: FamilyState
  onRefresh: () => Promise<void>
  onPatchConfig: (patch: Partial<ClockConfig>, debounceMs?: number) => void
  settingsNote: string | null
  settingsError: string | null
}) {
  const { device, config, activity, members } = state
  const birthdays = state.birthdays ?? []
  const holidays = state.holidays ?? []

  const [localName, setLocalName] = useState<string>(loadLocalName)
  const [compose, setCompose] = useState('')
  const [duration, setDuration] = useState(30)
  const [urgent, setUrgent] = useState(false)
  const [sending, setSending] = useState(false)
  const [sendError, setSendError] = useState<string | null>(null)
  const [sendNote, setSendNote] = useState<string | null>(null)
  const [previewPickId, setPreviewPickId] = useState<string | null>(null)
  const [nameOpen, setNameOpen] = useState(false)
  const [nameDraft, setNameDraft] = useState(localName)
  const [settingsOpen, setSettingsOpen] = useState(false)
  const [pendingSend, setPendingSend] = useState<PendingSend | null>(null)
  const [holidaysOpen, setHolidaysOpen] = useState(false)
  const [holidayFilter, setHolidayFilter] = useState<'all' | HolidayCategory>('all')
  const [otaRequesting, setOtaRequesting] = useState(false)
  const [otaError, setOtaError] = useState<string | null>(null)
  const [otaNote, setOtaNote] = useState<string | null>(null)

  const noteTimer = useRef<number | null>(null)
  useEffect(() => {
    return () => {
      if (noteTimer.current) window.clearTimeout(noteTimer.current)
    }
  }, [])

  const now = state.serverTime
  const birthdaysView = upcomingBirthdays(birthdays, now)

  // Holidays: all 2027 entries sorted by date, plus the next upcoming public holiday.
  const holidaysView = holidays
    .map((holiday) => ({ ...holiday, daysUntil: daysUntilDate(now, holiday.year, holiday.month, holiday.day) }))
    .sort((a, b) => a.daysUntil - b.daysUntil || a.title.localeCompare(b.title))
  const nextPublicHoliday =
    holidaysView.find((holiday) => holiday.category === 'public' && holiday.daysUntil >= 0) ?? null
  const holidayCounts: Record<'all' | HolidayCategory, number> = {
    all: holidaysView.length,
    public: holidaysView.filter((holiday) => holiday.category === 'public').length,
    bank: holidaysView.filter((holiday) => holiday.category === 'bank').length,
    executive: holidaysView.filter((holiday) => holiday.category === 'executive').length,
  }
  const filteredHolidays = holidayFilter === 'all' ? holidaysView : holidaysView.filter((holiday) => holiday.category === holidayFilter)

  // The current message for the live LED preview:
  // typed draft → tapped activity → active queued/delivered message → clock face.
  const draftPreview = previewSanitize(compose)
  const selectedActivity = previewPickId ? activity.find((item) => item.id === previewPickId) ?? null : null
  const activeActivity = activity.find((item) => item.status === 'queued' || item.status === 'delivered') ?? null

  let previewText: string | null = null
  let previewLabel = 'Live clock preview'
  let previewHint = ''
  if (draftPreview) {
    previewText = draftPreview
    previewLabel = 'Previewing your draft'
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

  /** Step 1: open the review dialog. Nothing is sent until the user confirms. */
  function requestSend(
    rawText: string,
    dur = duration,
    isUrgent = urgent,
    source: PendingSend['source'] = 'compose',
  ) {
    const text = rawText.trim()
    if (!text || sending) {
      if (!text) setSendError('Write a short message or tap a quick status.')
      return
    }
    setSendError(null)
    setSendNote(null)
    setPendingSend({ text, durationSec: dur, urgent: isUrgent, source })
  }

  function closeReview() {
    if (sending) return
    setPendingSend(null)
    setSendError(null)
  }

  /** Step 2: called only from the review dialog's Confirm & send button. */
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
          durationSec: pending.durationSec,
          urgent: pending.urgent,
          sender: localName,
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

  function openNameModal() {
    setNameDraft(localName)
    setNameOpen(true)
  }

  function saveLocalName() {
    const clean = nameDraft.replace(/\s+/g, ' ').trim().slice(0, 24) || 'Family'
    try {
      localStorage.setItem(NAME_KEY, clean)
    } catch {
      // Private browsing can refuse storage; the name still applies this session.
    }
    setLocalName(clean)
    setNameOpen(false)
  }

  const latestFirmware = state.firmware
  const updateAvailable = !!latestFirmware && device.firmware !== latestFirmware.latest

  const statusLine = device.online
    ? 'Syncing every 5 seconds. Everything is up to date.'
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
          <button
            type="button"
            className="name-chip"
            onClick={openNameModal}
            aria-label={`Sending as ${localName}. Change your name`}
          >
            <Avatar name={localName} size="sm" />
            <span className="name-chip__name">{localName}</span>
            <IoChevronDownOutline aria-hidden="true" className="name-chip__chevron" />
          </button>
          <IconButton aria-label="Clock settings" variant="gray" onClick={() => setSettingsOpen(true)}>
            <IoSettingsOutline />
          </IconButton>
        </div>
      </header>

      <main className="dashboard-columns">
        <div className="dashboard-column">
          {/* ------------------------------------------------ clock preview */}
          <Card padding="lg" className="clock-card">
            <CardHeader accessory={<DeviceBadge device={device} />}>
              <CardTitle as="h2">{device.name}</CardTitle>
              <CardDescription>{statusLine}</CardDescription>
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
          </Card>

          {/* ------------------------------------------------ activity */}
          <Card padding="lg" className="activity-card">
            <CardHeader
              accessory={
                <AvatarGroup max={4} size="sm">
                  {members.map((member) => (
                    <Avatar key={member.id} name={member.name} size="sm" />
                  ))}
                </AvatarGroup>
              }
            >
              <CardTitle as="h2">Family activity</CardTitle>
              <CardDescription>
                {state.queueCount > 0
                  ? `${state.queueCount} ${state.queueCount === 1 ? 'message' : 'messages'} in the queue.`
                  : 'Tap any message to replay it on the preview.'}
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
                  The first note the family sends will appear here with its delivery status.
                </Text>
              </div>
            ) : (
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
                      <Avatar name={item.memberName} size="sm" />
                      <span className="activity-row__body">
                        <span className="activity-row__head">
                          <Text variant="subheadline" weight="semibold" as="span">
                            {item.memberName}
                          </Text>
                          <Text variant="caption-2" tone="tertiary" as="span">
                            {formatAgo(item.createdAt, now)} · {item.durationSec}s
                            {item.priority > 0 ? ' · next' : ''}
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
            )}
          </Card>
        </div>

        <div className="dashboard-column">
          {/* ------------------------------------------------ compose */}
          <Card padding="lg" className="compose-card">
            <CardHeader>
              <CardTitle as="h2">Send a message</CardTitle>
              <CardDescription>Write something and it appears on the clock.</CardDescription>
            </CardHeader>

            <div className="compose-field">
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
            </div>

            <div className="quick-block">
              <Text variant="footnote" tone="secondary" weight="semibold">
                Quick statuses
              </Text>
              <div className="quick-grid">
                {state.quickStatuses.map((status) => (
                  <Button
                    key={status.text}
                    variant="gray"
                    size="sm"
                    fullWidth
                    disabled={sending}
                    onClick={() => requestSend(status.text, duration, urgent, 'quick')}
                  >
                    {status.label}
                  </Button>
                ))}
              </div>
            </div>

            <Separator />

            <div className="duration-row">
              <Text variant="footnote" tone="secondary" weight="semibold" as="span">
                Show for
              </Text>
              <div className="duration-options" role="group" aria-label="Show for">
                {DURATIONS.map((option) => (
                  <Button
                    key={option.value}
                    size="sm"
                    variant={duration === option.value ? 'tinted' : 'gray'}
                    aria-pressed={duration === option.value}
                    onClick={() => setDuration(option.value)}
                  >
                    {option.label}
                  </Button>
                ))}
              </div>
            </div>

            <Switch
              size="sm"
              checked={urgent}
              onCheckedChange={setUrgent}
              description="Jump ahead of waiting messages."
            >
              Play next
            </Switch>

            <Button
              pill
              fullWidth
              size="lg"
              leadingIcon={<IoEyeOutline />}
              disabled={!compose.trim() || sending}
              onClick={() => requestSend(compose, duration, urgent, 'compose')}
            >
              Preview &amp; send
            </Button>

            {(sendError || sendNote) && (
              <Text variant="footnote" tone={sendError ? 'danger' : 'success'} role="status">
                {sendError || sendNote}
              </Text>
            )}
          </Card>

          {/* ------------------------------------------------ birthdays */}
          <Card padding="lg" className="birthdays-card">
            <CardHeader accessory={<IoGiftOutline aria-hidden="true" className="card-glyph" />}>
              <CardTitle as="h2">Birthdays</CardTitle>
              <CardDescription>Send a birthday wish to the clock in one tap.</CardDescription>
            </CardHeader>

            {birthdaysView.length === 0 ? (
              <Text variant="subheadline" tone="secondary">
                No birthdays saved yet.
              </Text>
            ) : (
              <div className="birthday-list">
                {birthdaysView.map((birthday) => (
                  <div
                    key={birthday.id}
                    className={`birthday-row${birthday.isToday ? ' is-today' : ''}${birthday.isNext ? ' is-next' : ''}`}
                  >
                    <Avatar name={birthday.name} size="sm" />
                    <div className="birthday-row__body">
                      <span className="birthday-row__name">
                        <Text variant="subheadline" weight="semibold" as="span">
                          {birthday.name}
                        </Text>
                        {birthday.isToday && (
                          <Badge tone="success" variant="tinted" dot>
                            Today
                          </Badge>
                        )}
                      </span>
                      <Text variant="caption-1" tone="tertiary" as="span">
                        {birthday.dateLabel}
                        {birthday.isToday ? ' · Celebrate!' : birthday.isNext ? ' · Next up' : ''}
                      </Text>
                    </div>
                    <Button
                      size="sm"
                      variant={birthday.isToday ? 'filled' : 'tinted'}
                      leadingIcon={<IoGiftOutline />}
                      disabled={sending}
                      onClick={() =>
                        requestSend(`HAPPY BIRTHDAY ${birthday.name.toUpperCase()}`, 30, true, 'birthday')
                      }
                    >
                      Wish
                    </Button>
                  </div>
                ))}
              </div>
            )}
          </Card>

          {/* ------------------------------------------------ holidays */}
          <Card padding="lg" className="holidays-card">
            <CardHeader accessory={<IoCalendarOutline aria-hidden="true" className="card-glyph" />}>
              <CardTitle as="h2">Holidays 2027</CardTitle>
              <CardDescription>Uttar Pradesh · public, executive &amp; bank holidays.</CardDescription>
            </CardHeader>

            {nextPublicHoliday ? (
              <div className="holiday-next">
                <div className="date-tile" aria-hidden="true">
                  <span>{MONTHS_SHORT[nextPublicHoliday.month - 1]}</span>
                  <strong>{nextPublicHoliday.day}</strong>
                </div>
                <div className="holiday-next__body">
                  <Text variant="subheadline" weight="semibold" as="span">
                    {nextPublicHoliday.title}
                  </Text>
                  <Text variant="caption-1" tone="tertiary" as="span">
                    Next public holiday · {weekdayName(nextPublicHoliday.month, nextPublicHoliday.day, nextPublicHoliday.year)}
                    {' · '}
                    {nextPublicHoliday.daysUntil === 0
                      ? 'Today'
                      : nextPublicHoliday.daysUntil === 1
                        ? 'Tomorrow'
                        : `in ${nextPublicHoliday.daysUntil} days`}
                  </Text>
                </div>
              </div>
            ) : (
              <Text variant="subheadline" tone="secondary">
                No more public holidays in 2027. The full calendar is still available below.
              </Text>
            )}

            <Button
              variant="gray"
              size="sm"
              fullWidth
              leadingIcon={<IoCalendarOutline />}
              onClick={() => {
                setHolidayFilter('all')
                setHolidaysOpen(true)
              }}
            >
              Browse all {holidayCounts.all} holidays
            </Button>
          </Card>
        </div>
      </main>

      <footer className="page-footer">
        <MrpsCredit />
        <span className="page-footer__sep" aria-hidden="true">
          ·
        </span>
        <span className="page-footer__note">
          <IoCheckmarkCircle aria-hidden="true" />
          <Text variant="caption-2" tone="tertiary" as="span">
            Free plan only · No card required
          </Text>
        </span>
      </footer>

      {/* ------------------------------------------------ name modal */}
      <Modal
        open={nameOpen}
        onClose={() => setNameOpen(false)}
        title="Your name"
        description="Saved on this device only. It appears beside messages you send."
        size="sm"
        footer={
          <>
            <Button variant="gray" onClick={() => setNameOpen(false)}>
              Cancel
            </Button>
            <Button onClick={saveLocalName}>Save name</Button>
          </>
        }
      >
        <Field label="Display name">
          <Input
            fullWidth
            value={nameDraft}
            maxLength={24}
            placeholder="Papa, Mummy, …"
            autoComplete="off"
            onChange={(event) => setNameDraft(event.target.value)}
            onKeyDown={(event) => {
              if (event.key === 'Enter') saveLocalName()
            }}
          />
        </Field>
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
              {isNightHour(istHourNow(now))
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

          {latestFirmware && (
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
                      disabled={
                        otaRequesting ||
                        device.otaStatus === 'requested' ||
                        !device.online
                      }
                      onClick={() => void requestOtaUpdate()}
                    >
                      {device.otaStatus === 'requested'
                        ? 'Update requested — waiting for clock…'
                        : device.otaStatus === 'failed'
                          ? 'Retry update'
                          : 'Update clock'}
                    </Button>
                    {device.otaStatus === 'requested' && (
                      <Text variant="caption-1" tone="tertiary">
                        The clock downloads, verifies and flashes the firmware, then restarts automatically.
                      </Text>
                    )}
                    {device.otaStatus === 'failed' && (
                      <Text variant="caption-1" tone="danger">
                        The last update attempt failed. Retry when the clock is online.
                      </Text>
                    )}
                    {!device.online && device.otaStatus !== 'requested' && (
                      <Text variant="caption-1" tone="tertiary">
                        The clock must be online to install an update.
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

      {/* ------------------------------------------------ holidays modal */}
      <Modal
        open={holidaysOpen}
        onClose={() => setHolidaysOpen(false)}
        title="Holidays 2027"
        description={`Uttar Pradesh government calendar: ${holidayCounts.public} public, ${holidayCounts.bank} bank-only and ${holidayCounts.executive} executive-order holidays. Moon-sighting festivals may shift by a day; banks stay open on Maharishi Valmiki Jayanti.`}
        size="lg"
        footer={<Button onClick={() => setHolidaysOpen(false)}>Done</Button>}
      >
        <div className="holiday-modal">
          <div className="holiday-filters" role="group" aria-label="Holiday type">
            {HOLIDAY_FILTERS.map((option) => (
              <Button
                key={option.value}
                size="sm"
                variant={holidayFilter === option.value ? 'tinted' : 'gray'}
                aria-pressed={holidayFilter === option.value}
                onClick={() => setHolidayFilter(option.value)}
              >
                {option.label} {holidayCounts[option.value]}
              </Button>
            ))}
          </div>

          <div className="holiday-list">
            {filteredHolidays.map((holiday) => (
              <div key={holiday.id} className="holiday-row">
                <div className="date-tile date-tile--sm" aria-hidden="true">
                  <span>{MONTHS_SHORT[holiday.month - 1]}</span>
                  <strong>{holiday.day}</strong>
                </div>
                <div className="holiday-row__body">
                  <Text variant="subheadline" weight="semibold" as="span">
                    {holiday.title}
                  </Text>
                  <Text variant="caption-2" tone="tertiary" as="span">
                    {weekdayName(holiday.month, holiday.day, holiday.year)} · {holiday.year}
                  </Text>
                </div>
                <Badge tone={HOLIDAY_TONE[holiday.category] ?? 'neutral'} variant="tinted">
                  {HOLIDAY_LABEL[holiday.category] ?? holiday.category}
                </Badge>
                <Button
                  size="sm"
                  variant="plain"
                  disabled={sending}
                  onClick={() => {
                    setHolidaysOpen(false)
                    requestSend(`TODAY ${holiday.title.toUpperCase()}`, 10, false, 'holiday')
                  }}
                >
                  Show
                </Button>
              </div>
            ))}
          </div>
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
              <Text variant="footnote" tone="secondary" as="span">
                {pendingSend.durationSec} seconds · {pendingSend.urgent ? 'Play next' : 'Normal queue'} · from{' '}
                {localName}
              </Text>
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

function Root() {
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
    />
  )
}

export default function App() {
  return (
    <MayProvider theme="system">
      <Root />
    </MayProvider>
  )
}
