import { useCallback, useEffect, useState } from 'react'
import type { FormEvent } from 'react'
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
  Spinner,
  Text,
} from '@adit_firdaus/may-ui'
import {
  IoArrowBackOutline,
  IoCloudDoneOutline,
  IoMoonOutline,
  IoRefreshOutline,
  IoSunnyOutline,
} from 'react-icons/io5'
import { BrandMark, MrpsByline, MrpsCredit } from './brand'

type Theme = 'light' | 'dark'

type AdminClock = {
  id: string
  firmware: string | null
  online: boolean
  lastSeenAt: number | null
  rssi: number | null
  heap: number | null
  uptimeS: number | null
  state: string | null
  currentText: string | null
  otaVerifiedVersion: string | null
}

type AdminState = {
  serverTime: number
  firmware: { latest: string; size: number; notes: string; builtAt: string | null } | null
  ota: {
    status: string | null
    target: string | null
    verified: number
    total: number
    canary: string | null
  }
  summary: { total: number; online: number; outdated: number; upToDate: number }
  clocks: AdminClock[]
}

class AdminApiError extends Error {
  status: number
  constructor(message: string, status: number) {
    super(message)
    this.status = status
  }
}

const SESSION_KEY = 'family-clock-admin'

function readSessionPassword(): string {
  try {
    return sessionStorage.getItem(SESSION_KEY) || ''
  } catch {
    return ''
  }
}

async function adminFetch<T>(path: string, password: string, options: RequestInit = {}): Promise<T> {
  const headers: Record<string, string> = {
    ...(options.headers as Record<string, string> | undefined),
    'X-Admin-Password': password,
  }
  if (options.body !== undefined) headers['Content-Type'] = 'application/json'
  const res = await fetch(path, { cache: 'no-store', ...options, headers })
  const data = (await res.json().catch(() => ({}))) as T & { error?: string }
  if (!res.ok) throw new AdminApiError(data.error || `Request failed (${res.status})`, res.status)
  return data
}

function formatAgo(timestamp: number, now: number): string {
  const diff = Math.max(0, now - timestamp)
  if (diff < 15_000) return 'just now'
  if (diff < 60_000) return `${Math.floor(diff / 1000)}s ago`
  if (diff < 3_600_000) return `${Math.floor(diff / 60_000)}m ago`
  if (diff < 86_400_000) return `${Math.floor(diff / 3_600_000)}h ago`
  return `${Math.floor(diff / 86_400_000)}d ago`
}

function formatUptime(seconds: number): string {
  if (seconds < 60) return `${Math.round(seconds)}s`
  if (seconds < 3600) return `${Math.floor(seconds / 60)}m`
  if (seconds < 86_400) return `${Math.floor(seconds / 3600)}h ${Math.floor((seconds % 3600) / 60)}m`
  return `${Math.floor(seconds / 86_400)}d ${Math.floor((seconds % 86_400) / 3600)}h`
}

export function Management({ theme, onToggleTheme }: { theme: Theme; onToggleTheme: () => void }) {
  const initialPassword = readSessionPassword()
  const [password, setPassword] = useState(initialPassword)
  const [draft, setDraft] = useState(initialPassword)
  const [authed, setAuthed] = useState(false)
  const [checking, setChecking] = useState(Boolean(initialPassword))
  const [busy, setBusy] = useState(false)
  const [authError, setAuthError] = useState<string | null>(null)
  const [loadError, setLoadError] = useState<string | null>(null)
  const [state, setState] = useState<AdminState | null>(null)
  const [updating, setUpdating] = useState(false)
  const [updateNote, setUpdateNote] = useState<string | null>(null)
  const [updateError, setUpdateError] = useState<string | null>(null)

  const loadState = useCallback(async (pwd: string): Promise<boolean> => {
    try {
      const next = await adminFetch<AdminState>('/api/admin/state', pwd)
      setState(next)
      setAuthed(true)
      setAuthError(null)
      setLoadError(null)
      return true
    } catch (err) {
      if (err instanceof AdminApiError && err.status === 401) {
        setAuthed(false)
        setState(null)
        setAuthError(pwd ? 'Wrong password. Try again.' : null)
        try {
          sessionStorage.removeItem(SESSION_KEY)
        } catch {
          // ignore storage failure
        }
      } else {
        setLoadError(err instanceof Error ? err.message : 'Could not load clock status.')
      }
      return false
    }
  }, [])

  useEffect(() => {
    if (!initialPassword) return
    let cancelled = false
    setBusy(true)
    void loadState(initialPassword).finally(() => {
      if (cancelled) return
      setBusy(false)
      setChecking(false)
    })
    return () => {
      cancelled = true
    }
  }, [initialPassword, loadState])

  useEffect(() => {
    if (!authed || !password) return
    const tick = () => {
      if (!document.hidden) void loadState(password)
    }
    const timer = window.setInterval(tick, 5000)
    document.addEventListener('visibilitychange', tick)
    return () => {
      window.clearInterval(timer)
      document.removeEventListener('visibilitychange', tick)
    }
  }, [authed, password, loadState])

  async function unlock(event: FormEvent) {
    event.preventDefault()
    if (busy) return
    if (!draft.trim()) {
      setAuthError('Enter the management password.')
      return
    }
    setBusy(true)
    setAuthError(null)
    const ok = await loadState(draft)
    if (ok) {
      try {
        sessionStorage.setItem(SESSION_KEY, draft)
      } catch {
        // session-only when storage is unavailable
      }
      setPassword(draft)
    }
    setBusy(false)
  }

  function lock() {
    try {
      sessionStorage.removeItem(SESSION_KEY)
    } catch {
      // ignore
    }
    setPassword('')
    setDraft('')
    setAuthed(false)
    setState(null)
    setAuthError(null)
    setLoadError(null)
    setUpdateNote(null)
    setUpdateError(null)
  }

  async function requestUpdate() {
    if (updating) return
    setUpdating(true)
    setUpdateError(null)
    setUpdateNote(null)
    try {
      const res = await adminFetch<{ ok: boolean; message?: string }>(
        '/api/admin/firmware/update',
        password,
        { method: 'POST', body: JSON.stringify({}) },
      )
      setUpdateNote(res.message || 'Update requested.')
      await loadState(password)
    } catch (err) {
      if (err instanceof AdminApiError && err.status === 401) {
        lock()
        setAuthError('Session expired. Enter the password again.')
      } else {
        setUpdateError(err instanceof Error ? err.message : 'Could not request the update.')
      }
    } finally {
      setUpdating(false)
    }
  }

  const latest = state?.firmware?.latest ?? null
  const total = state?.summary.total ?? 0
  const onlineCount = state?.summary.online ?? 0
  const offlineCount = Math.max(0, total - onlineCount)
  const outdated = state?.summary.outdated ?? 0
  const allLatest = total > 0 && outdated === 0
  const requested = state?.ota.status === 'requested'
  const failed = state?.ota.status === 'failed'
  const verifiedCount = state?.ota.verified ?? 0
  const otaTotal = state?.ota.total ?? total
  const canary = state?.ota.canary ?? null

  let updateLabel = 'Update one clock at a time'
  if (requested) {
    updateLabel = canary ? `Updating ${canary} first — waiting for checks…` : 'Update requested — waiting for a clock…'
  } else if (failed) updateLabel = 'Retry update'
  else if (allLatest) updateLabel = 'All clocks up to date'
  else if (outdated > 0) updateLabel = `Update one clock at a time (${outdated} pending)`

  return (
    <div className="page-shell manage-shell">
      <header className="topbar">
        <div className="topbar__brand">
          <BrandMark />
          <div className="brand-copy">
            <Heading level={1} size="title-2">
              Clock management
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
          {authed && (
            <Button variant="plain" size="sm" onClick={lock}>
              Lock
            </Button>
          )}
          <Button
            variant="gray"
            size="sm"
            leadingIcon={<IoArrowBackOutline />}
            onClick={() => {
              window.location.href = '/'
            }}
          >
            Clock
          </Button>
        </div>
      </header>

      {!authed ? (
        <main className="manage-login-wrap">
          <Card padding="lg" className="manage-login-card">
            <CardHeader>
              <CardTitle as="h2">Management</CardTitle>
              <CardDescription>
                Enter the management password to check every clock and send firmware updates.
              </CardDescription>
            </CardHeader>
            {checking ? (
              <div className="manage-checking">
                <Spinner size="md" label="Checking session…" />
              </div>
            ) : (
              <form className="manage-login-form" onSubmit={unlock}>
                <Field label="Password" error={authError ?? undefined}>
                  <Input
                    fullWidth
                    type="password"
                    value={draft}
                    placeholder="Password"
                    autoComplete="current-password"
                    autoFocus
                    onChange={(event) => {
                      setDraft(event.target.value)
                      setAuthError(null)
                    }}
                  />
                </Field>
                <Button pill fullWidth size="lg" type="submit" loading={busy}>
                  Unlock
                </Button>
              </form>
            )}
            <Text variant="footnote" tone="tertiary">
              Only clock status and firmware updates are available here.
            </Text>
          </Card>
        </main>
      ) : (
        <main className="dashboard-stack manage-main">
          {(loadError || updateError) && (
            <Text variant="footnote" tone="danger" role="alert">
              {loadError || updateError}
            </Text>
          )}
          {state && (
            <>
              <div className="manage-grid">
                <Card padding="lg" className="manage-card">
                  <CardHeader
                    accessory={
                      <Button
                        variant="plain"
                        size="sm"
                        leadingIcon={<IoRefreshOutline />}
                        onClick={() => void loadState(password)}
                      >
                        Refresh
                      </Button>
                    }
                  >
                    <CardTitle as="h2">Clocks</CardTitle>
                    <CardDescription>Live status of every registered board.</CardDescription>
                  </CardHeader>
                  <div className="manage-stat">
                    <span className="manage-stat__big">{onlineCount}</span>
                    <span className="manage-stat__sub">/ {total} online</span>
                  </div>
                  <div className="manage-pills">
                    <Badge tone={total > 0 && offlineCount === 0 ? 'success' : 'warning'} variant="tinted" dot>
                      {onlineCount} online
                    </Badge>
                    {offlineCount > 0 && (
                      <Badge tone="neutral" variant="tinted" dot>
                        {offlineCount} offline
                      </Badge>
                    )}
                    <Badge tone="tint" variant="tinted">
                      {total} registered
                    </Badge>
                  </div>
                  <Text variant="footnote" tone="secondary">
                    Boards check in every 5 seconds. Offline clocks keep their settings and catch up when they
                    reconnect.
                  </Text>
                </Card>

                <Card padding="lg" className="manage-card">
                  <CardHeader
                    accessory={
                      allLatest ? (
                        <Badge tone="success" variant="tinted" dot>
                          Up to date
                        </Badge>
                      ) : requested ? (
                        <Badge tone="tint" variant="tinted" dot>
                          Updating
                        </Badge>
                      ) : failed ? (
                        <Badge tone="danger" variant="tinted" dot>
                          Failed
                        </Badge>
                      ) : (
                        <Badge tone="warning" variant="tinted" dot>
                          Update available
                        </Badge>
                      )
                    }
                  >
                    <CardTitle as="h2">Firmware</CardTitle>
                    <CardDescription>
                      Rolls out to one clock at a time; the next clock waits for health checks to pass.
                    </CardDescription>
                  </CardHeader>
                  <div className="manage-fw-versions">
                    <div className="manage-fw-version">
                      <Text variant="caption-2" tone="tertiary" as="span">
                        Latest
                      </Text>
                      <Text variant="subheadline" weight="semibold" as="span">
                        {latest || '—'}
                      </Text>
                    </div>
                    <div className="manage-fw-version">
                      <Text variant="caption-2" tone="tertiary" as="span">
                        On latest
                      </Text>
                      <Text variant="subheadline" weight="semibold" as="span">
                        {state.summary.upToDate} / {total}
                      </Text>
                    </div>
                    {requested && (
                      <div className="manage-fw-version">
                        <Text variant="caption-2" tone="tertiary" as="span">
                          Verified
                        </Text>
                        <Text variant="subheadline" weight="semibold" as="span">
                          {verifiedCount} / {otaTotal}
                        </Text>
                      </div>
                    )}
                    {requested && state.ota.target && (
                      <div className="manage-fw-version">
                        <Text variant="caption-2" tone="tertiary" as="span">
                          Target
                        </Text>
                        <Text variant="subheadline" weight="semibold" as="span">
                          {state.ota.target}
                        </Text>
                      </div>
                    )}
                  </div>
                  {state.firmware?.notes && (
                    <Text variant="footnote" tone="secondary">
                      {state.firmware.notes}
                    </Text>
                  )}
                  <div className="manage-actions">
                    <Button
                      pill
                      fullWidth
                      size="lg"
                      leadingIcon={<IoCloudDoneOutline />}
                      loading={updating}
                      disabled={updating || requested || total === 0 || allLatest}
                      onClick={() => void requestUpdate()}
                    >
                      {updateLabel}
                    </Button>
                  </div>
                  {(requested || updateNote) && (
                    <Text variant="footnote" tone="tertiary">
                      {updateNote ||
                        (canary
                          ? `One clock at a time: ${canary} is updating first. The next clock is not offered the update until this clock reports back online on ${latest} with a known state, enough free memory and at least 45 seconds of stable uptime.`
                          : 'One clock at a time: the next clock is not offered the update until the current clock reports back online on the new firmware and passes health checks.')}
                    </Text>
                  )}
                </Card>
              </div>

              <Card padding="lg" className="manage-clocks-card">
                <CardHeader>
                  <CardTitle as="h2">All clocks</CardTitle>
                  <CardDescription>
                    {total} registered · {onlineCount} online · {state.summary.upToDate} on {latest || 'latest'}
                  </CardDescription>
                </CardHeader>
                {state.clocks.length === 0 ? (
                  <Text variant="subheadline" tone="secondary">
                    No clocks have checked in yet. Flash a board with firmware 2.4.6 or newer and it will appear
                    here automatically.
                  </Text>
                ) : (
                  <div className="manage-clock-list">
                    {state.clocks.map((clock) => {
                      const outdatedClock = Boolean(latest && clock.firmware !== latest)
                      const verifiedClock = Boolean(latest && clock.otaVerifiedVersion === latest)
                      const isCanary = requested && canary === clock.id
                      return (
                        <div key={clock.id} className="manage-clock-row">
                          <span
                            className={`manage-clock__dot${clock.online ? ' is-online' : ''}`}
                            aria-hidden="true"
                          />
                          <div className="manage-clock__main">
                            <span className="manage-clock__id">{clock.id}</span>
                            <span className="manage-clock__meta">
                              <span>
                                {clock.online
                                  ? 'Online'
                                  : clock.lastSeenAt
                                    ? `Seen ${formatAgo(clock.lastSeenAt, state.serverTime)}`
                                    : 'Never seen'}
                              </span>
                              {clock.online && clock.lastSeenAt && (
                                <span>Checked {formatAgo(clock.lastSeenAt, state.serverTime)}</span>
                              )}
                              {clock.rssi !== null && <span>Wi-Fi {clock.rssi} dBm</span>}
                              {clock.heap !== null && <span>Heap {Math.round(clock.heap / 1024)} KB</span>}
                              {clock.uptimeS !== null && <span>Up {formatUptime(clock.uptimeS)}</span>}
                              {clock.state && <span>{clock.state}</span>}
                            </span>
                          </div>
                          <div className="manage-clock__side">
                            <Badge tone={outdatedClock ? 'warning' : 'success'} variant="tinted">
                              {clock.firmware || 'unknown'}
                            </Badge>
                            {isCanary && (
                              <Badge tone="tint" variant="tinted" dot>
                                Updating first
                              </Badge>
                            )}
                            {isCanary && outdatedClock && (
                              <Badge tone="warning" variant="tinted" dot>
                                Update pending
                              </Badge>
                            )}
                            {!isCanary && requested && verifiedClock && (
                              <Badge tone="success" variant="tinted" dot>
                                Verified
                              </Badge>
                            )}
                            {!requested && outdatedClock && (
                              <Badge tone="warning" variant="tinted" dot>
                                Update pending
                              </Badge>
                            )}
                            {requested && !isCanary && !outdatedClock && !verifiedClock && (
                              <Badge tone="warning" variant="tinted" dot>
                                Awaiting health checks
                              </Badge>
                            )}
                            {requested && !isCanary && outdatedClock && !verifiedClock && (
                              <Badge tone="neutral" variant="tinted" dot>
                                Waiting for its turn
                              </Badge>
                            )}
                          </div>
                        </div>
                      )
                    })}
                  </div>
                )}
              </Card>
            </>
          )}
        </main>
      )}

      <footer className="page-footer">
        <MrpsCredit />
        <span className="page-footer__sep" aria-hidden="true">
          ·
        </span>
        <span className="page-footer__note">
          <Text variant="caption-2" tone="tertiary" as="span">
            Clock management
          </Text>
        </span>
      </footer>
    </div>
  )
}
