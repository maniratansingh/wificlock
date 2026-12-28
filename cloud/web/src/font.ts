// 5x7 bitmap font for the LED matrix preview. Uppercase only, matching the
// clock's on-device sanitizer (A-Z, 0-9, space, - . : / ( )).

const GLYPHS: Record<string, string[]> = {
  A: ['.###.', '#...#', '#...#', '#####', '#...#', '#...#', '#...#'],
  B: ['####.', '#...#', '#...#', '####.', '#...#', '#...#', '####.'],
  C: ['.###.', '#...#', '#....', '#....', '#....', '#...#', '.###.'],
  D: ['####.', '#...#', '#...#', '#...#', '#...#', '#...#', '####.'],
  E: ['#####', '#....', '#....', '####.', '#....', '#....', '#####'],
  F: ['#####', '#....', '#....', '####.', '#....', '#....', '#....'],
  G: ['.###.', '#...#', '#....', '#.###', '#...#', '#...#', '.###.'],
  H: ['#...#', '#...#', '#...#', '#####', '#...#', '#...#', '#...#'],
  I: ['#####', '..#..', '..#..', '..#..', '..#..', '..#..', '#####'],
  J: ['..###', '....#', '....#', '....#', '....#', '#...#', '.###.'],
  K: ['#...#', '#..#.', '#.#..', '##...', '#.#..', '#..#.', '#...#'],
  L: ['#....', '#....', '#....', '#....', '#....', '#....', '#####'],
  M: ['#...#', '##.##', '#.#.#', '#.#.#', '#...#', '#...#', '#...#'],
  N: ['#...#', '##..#', '#.#.#', '#..##', '#...#', '#...#', '#...#'],
  O: ['.###.', '#...#', '#...#', '#...#', '#...#', '#...#', '.###.'],
  P: ['####.', '#...#', '#...#', '####.', '#....', '#....', '#....'],
  Q: ['.###.', '#...#', '#...#', '#...#', '#.#.#', '#..#.', '.##.#'],
  R: ['####.', '#...#', '#...#', '####.', '#.#..', '#..#.', '#...#'],
  S: ['.####', '#....', '#....', '.###.', '....#', '....#', '####.'],
  T: ['#####', '..#..', '..#..', '..#..', '..#..', '..#..', '..#..'],
  U: ['#...#', '#...#', '#...#', '#...#', '#...#', '#...#', '.###.'],
  V: ['#...#', '#...#', '#...#', '#...#', '#...#', '.#.#.', '..#..'],
  W: ['#...#', '#...#', '#...#', '#.#.#', '#.#.#', '##.##', '#...#'],
  X: ['#...#', '#...#', '.#.#.', '..#..', '.#.#.', '#...#', '#...#'],
  Y: ['#...#', '#...#', '.#.#.', '..#..', '..#..', '..#..', '..#..'],
  Z: ['#####', '....#', '...#.', '..#..', '.#...', '#....', '#####'],
  '0': ['.###.', '#...#', '#..##', '#.#.#', '##..#', '#...#', '.###.'],
  '1': ['..#..', '.##..', '..#..', '..#..', '..#..', '..#..', '.###.'],
  '2': ['.###.', '#...#', '....#', '...#.', '..#..', '.#...', '#####'],
  '3': ['####.', '....#', '....#', '.###.', '....#', '....#', '####.'],
  '4': ['...#.', '..##.', '.#.#.', '#..#.', '#####', '...#.', '...#.'],
  '5': ['#####', '#....', '####.', '....#', '....#', '#...#', '.###.'],
  '6': ['.###.', '#....', '#....', '####.', '#...#', '#...#', '.###.'],
  '7': ['#####', '....#', '...#.', '..#..', '.#...', '.#...', '.#...'],
  '8': ['.###.', '#...#', '#...#', '.###.', '#...#', '#...#', '.###.'],
  '9': ['.###.', '#...#', '#...#', '.####', '....#', '....#', '.###.'],
  ' ': ['.....', '.....', '.....', '.....', '.....', '.....', '.....'],
  '-': ['.....', '.....', '.....', '#####', '.....', '.....', '.....'],
  '.': ['.....', '.....', '.....', '.....', '.....', '.##..', '.##..'],
  ':': ['.....', '.##..', '.##..', '.....', '.##..', '.##..', '.....'],
  '/': ['....#', '....#', '...#.', '..#..', '.#...', '#....', '#....'],
  '(': ['...#.', '..#..', '.#...', '.#...', '.#...', '..#..', '...#.'],
  ')': ['.#...', '..#..', '...#.', '...#.', '...#.', '..#..', '.#...'],
}

/** One byte per column, bit 0 = top row … bit 6 = bottom row. */
export function textColumns(text: string): number[] {
  const cols: number[] = []
  const chars = Array.from(text.toUpperCase())
  chars.forEach((ch, index) => {
    const glyph = GLYPHS[ch] ?? GLYPHS[' ']
    for (let x = 0; x < 5; x++) {
      let bits = 0
      for (let y = 0; y < 7; y++) if (glyph[y][x] === '#') bits |= 1 << y
      cols.push(bits)
    }
    if (index < chars.length - 1) {
      cols.push(0) // one-pixel letter spacing
    }
  })
  return cols
}

// 3x5 digits used by the clock face, matching the firmware's DIGITS table.
const DIGITS_3X5 = [
  [0b111, 0b101, 0b101, 0b101, 0b111],
  [0b010, 0b110, 0b010, 0b010, 0b111],
  [0b111, 0b001, 0b111, 0b100, 0b111],
  [0b111, 0b001, 0b111, 0b001, 0b111],
  [0b101, 0b101, 0b111, 0b001, 0b001],
  [0b111, 0b100, 0b111, 0b001, 0b111],
  [0b111, 0b100, 0b111, 0b101, 0b111],
  [0b111, 0b001, 0b001, 0b001, 0b001],
  [0b111, 0b101, 0b111, 0b101, 0b111],
  [0b111, 0b101, 0b111, 0b001, 0b111],
]

function putDigit(cols: Uint8Array, digit: number, x0: number, y0: number): void {
  const rows = DIGITS_3X5[Math.max(0, Math.min(9, digit))]
  for (let row = 0; row < 5; row++) {
    for (let col = 0; col < 3; col++) {
      if ((rows[row] >> (2 - col)) & 1) cols[x0 + col] |= 1 << (y0 + row)
    }
  }
}

/**
 * Mirrors the firmware's drawSecondsRoll(): the old 3×5 digit sits above the
 * new one in a 10-row strip and the window slides down by `step` (0..5).
 */
function rollDigit(
  cols: Uint8Array,
  fromDigit: number,
  toDigit: number,
  x0: number,
  y0: number,
  step: number,
): void {
  for (let col = 0; col < 3; col++) {
    for (let row = 0; row < 5; row++) {
      const src = row + step
      const digit = src < 5 ? fromDigit : toDigit
      const digitRow = src < 5 ? src : src - 5
      if (digitRow < 0 || digitRow >= 5) continue
      if ((DIGITS_3X5[Math.max(0, Math.min(9, digit))][digitRow] >> (2 - col)) & 1) {
        cols[x0 + col] |= 1 << (y0 + row)
      }
    }
  }
}

/**
 * One animation frame of the clock face. `step` 0..5 is the retro seconds flip
 * position (5 = settled / no animation). Tens stay still when unchanged.
 */
export function clockFrameColumns(
  hour: number,
  minute: number,
  second: number,
  fromSecond: number = second,
  step: number = 5,
): Uint8Array {
  const cols = new Uint8Array(32)
  const h1 = Math.floor(hour / 10) % 10
  const h2 = hour % 10
  const m1 = Math.floor(minute / 10) % 10
  const m2 = minute % 10
  const fromS1 = Math.floor(fromSecond / 10) % 10
  const fromS2 = fromSecond % 10
  const toS1 = Math.floor(second / 10) % 10
  const toS2 = second % 10
  const y = 1
  putDigit(cols, h1, 2, y)
  putDigit(cols, h2, 6, y)
  putDigit(cols, m1, 12, y)
  putDigit(cols, m2, 16, y)
  if (step >= 5) {
    putDigit(cols, toS1, 22, y)
    putDigit(cols, toS2, 26, y)
  } else {
    if (fromS1 === toS1) putDigit(cols, toS1, 22, y)
    else rollDigit(cols, fromS1, toS1, 22, y, step)
    rollDigit(cols, fromS2, toS2, 26, y, step)
  }
  if (second % 2 === 0) {
    cols[10] |= 1 << (y + 1)
    cols[10] |= 1 << (y + 3)
    cols[20] |= 1 << (y + 1)
    cols[20] |= 1 << (y + 3)
  }
  return cols
}

/** 32 columns for HH:MM:SS in the same layout as the firmware clock. */
export function clockColumns(hour: number, minute: number, second: number): Uint8Array {
  return clockFrameColumns(hour, minute, second, second, 5)
}
