// MRPS brand elements shared across the Family Clock app.

export const MRPS_URL = 'https://mrps.in'
export const MRPS_AUTHOR = 'Mani Ratan Singh (MRPS)'

export function BrandMark({ size = 44 }: { size?: number }) {
  const dots: [number, number][] = [
    [0, 0], [1, 0], [2, 0],
    [0, 1], [2, 1],
    [0, 2], [1, 2], [2, 2],
  ]
  return (
    <span className="brand-mark" style={{ width: size, height: size }} aria-hidden="true">
      <span className="brand-mark__dots">
        {dots.map(([x, y], index) => (
          <span
            key={`${x}-${y}`}
            className={`brand-mark__dot${index === 4 ? ' brand-mark__dot--teal' : ''}`}
            style={{ gridColumn: x + 1, gridRow: y + 1 }}
          />
        ))}
      </span>
    </span>
  )
}

export function MrpsWordmark() {
  return (
    <span className="mrps-wordmark" aria-hidden="true">
      <span className="mrps-wordmark__dot" />
      MRPS
    </span>
  )
}

export function MrpsByline() {
  return (
    <a className="brand-by" href={MRPS_URL} target="_blank" rel="noreferrer">
      by <MrpsWordmark />
    </a>
  )
}

export function MrpsCredit() {
  return (
    <a className="mrps-credit" href={MRPS_URL} target="_blank" rel="noreferrer">
      <MrpsWordmark />
      <span className="mrps-credit__domain">mrps.in</span>
    </a>
  )
}
