import { useEffect, useRef } from 'react'
import { clockFrameColumns, textColumns } from './font'

interface MatrixPreviewProps {
  /** Message to scroll. When null/empty the clock face is rendered. */
  text: string | null
  timezone: string
}

const COLS = 32
const ROWS = 8
const CELL = 32
const PAD = 20
const W = COLS * CELL + PAD * 2
const H = ROWS * CELL + PAD * 2
const OFF_COLOR = '#211c20'
const ON_COLOR = '#ff5a36'
const ON_CORE = '#ffe0d2'

export function MatrixPreview({ text, timezone }: MatrixPreviewProps) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null)

  useEffect(() => {
    const canvas = canvasRef.current
    if (!canvas) return
    const ctx = canvas.getContext('2d')
    if (!ctx) return

    let frame = 0
    const start = performance.now()
    const message = (text || '').trim()
    const cols = message ? textColumns(message) : null

    const formatter = new Intl.DateTimeFormat('en-GB', {
      timeZone: timezone || 'Asia/Kolkata',
      hour: '2-digit',
      minute: '2-digit',
      second: '2-digit',
      hourCycle: 'h23',
    })
    let previousSecond = -1
    let rollFromSecond = -1
    let rollStartMs = 0
    const ROLL_MS = 200
    const ROLL_STEP_MS = 40

    const clockFrameForNow = (nowMs: number): Uint8Array => {
      const parts = formatter.formatToParts(new Date())
      let hour = 0
      let minute = 0
      let second = 0
      for (const part of parts) {
        if (part.type === 'hour') hour = Number(part.value) % 24
        if (part.type === 'minute') minute = Number(part.value)
        if (part.type === 'second') second = Number(part.value)
      }

      if (second !== previousSecond) {
        if (previousSecond >= 0 && second === (previousSecond + 1) % 60) {
          rollFromSecond = previousSecond
          rollStartMs = nowMs
        } else {
          // First frame or a clock jump (tab asleep / NTP) snaps without rolling.
          rollFromSecond = -1
        }
        previousSecond = second
      }

      let step = 5
      if (rollFromSecond >= 0) {
        const elapsed = nowMs - rollStartMs
        if (elapsed <= ROLL_MS) {
          step = Math.min(5, Math.floor(elapsed / ROLL_STEP_MS))
        } else {
          rollFromSecond = -1
        }
      }
      return rollFromSecond >= 0
        ? clockFrameColumns(hour, minute, second, rollFromSecond, step)
        : clockFrameColumns(hour, minute, second)
    }

    const drawDot = (col: number, row: number, on: boolean) => {
      const cx = PAD + col * CELL + CELL / 2
      const cy = PAD + row * CELL + CELL / 2
      ctx.beginPath()
      if (on) {
        ctx.save()
        ctx.shadowColor = 'rgba(255, 90, 54, 0.9)'
        ctx.shadowBlur = 18
        ctx.fillStyle = ON_COLOR
        ctx.arc(cx, cy, 11.5, 0, Math.PI * 2)
        ctx.fill()
        ctx.restore()
        ctx.beginPath()
        ctx.fillStyle = ON_CORE
        ctx.arc(cx - 3.3, cy - 3.3, 3.3, 0, Math.PI * 2)
        ctx.fill()
      } else {
        ctx.fillStyle = OFF_COLOR
        ctx.arc(cx, cy, 11, 0, Math.PI * 2)
        ctx.fill()
      }
    }

    const draw = (now: number) => {
      ctx.clearRect(0, 0, W, H)

      // All LEDs off first, then the lit pixels of the current frame.
      for (let col = 0; col < COLS; col++) {
        for (let row = 0; row < ROWS; row++) drawDot(col, row, false)
      }

      if (cols) {
        const total = cols.length
        let offset = 0
        if (total <= COLS) {
          offset = Math.floor((COLS - total) / 2)
        } else {
          const cycle = total + COLS + 10
          const travelled = ((now - start) / 1000) * 26 // columns per second
          offset = COLS - Math.floor(travelled % cycle)
        }
        for (let x = 0; x < COLS; x++) {
          const source = x - offset
          if (source < 0 || source >= total) continue
          const bits = cols[source]
          for (let row = 0; row < ROWS; row++) {
            if (bits & (1 << row)) drawDot(x, row, true)
          }
        }
      } else {
        const bits = clockFrameForNow(now)
        for (let x = 0; x < COLS; x++) {
          const value = bits[x]
          if (!value) continue
          for (let row = 0; row < ROWS; row++) {
            if (value & (1 << row)) drawDot(x, row, true)
          }
        }
      }

      frame = requestAnimationFrame(draw)
    }

    frame = requestAnimationFrame(draw)
    return () => cancelAnimationFrame(frame)
  }, [text, timezone])

  return (
    <canvas
      ref={canvasRef}
      className="matrix-canvas"
      width={W}
      height={H}
      role="img"
      aria-label={text ? `LED matrix preview: ${text}` : 'LED matrix clock preview'}
    />
  )
}
