#!/usr/bin/env node
// Builds the ESP32-C3 firmware and publishes it as a static OTA asset:
//   web/public/firmware/wificlock_c3-<version>.bin
//   web/public/firmware/manifest.json
// Then `npm run build` copies them into dist/ and `wrangler deploy` publishes them.
// No R2 / paid storage is used.
import { createHash } from 'node:crypto'
import { spawnSync } from 'node:child_process'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const here = path.dirname(fileURLToPath(import.meta.url))
const cloudDir = path.resolve(here, '..')
const repoDir = path.resolve(cloudDir, '..')
const sketchDir = path.join(repoDir, 'wificlock_c3')
const sketchFile = path.join(sketchDir, 'wificlock_c3.ino')
const buildDir = path.join(cloudDir, '.firmware-build')
const outDir = path.join(cloudDir, 'web', 'public', 'firmware')

const source = fs.readFileSync(sketchFile, 'utf8')
const versionMatch = source.match(/FIRMWARE_VERSION\s*=\s*"([^"]+)"/)
if (!versionMatch) {
  console.error('Could not find FIRMWARE_VERSION in wificlock_c3.ino')
  process.exit(1)
}
const version = versionMatch[1]

const candidates = [
  process.env.ARDUINO_CLI,
  '/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli',
  'arduino-cli',
].filter(Boolean)
const cli = candidates.find((candidate) => candidate === 'arduino-cli' || fs.existsSync(candidate))
if (!cli) {
  console.error('arduino-cli not found. Set ARDUINO_CLI to its path.')
  process.exit(1)
}

const fqbn =
  process.env.FIRMWARE_FQBN ||
  'esp32:esp32:esp32c3:CDCOnBoot=cdc,PartitionScheme=min_spiffs'

console.log(`Building firmware ${version} (${fqbn})...`)
const compile = spawnSync(
  cli,
  ['compile', '--fqbn', fqbn, '--build-path', buildDir, sketchDir],
  { stdio: 'inherit' },
)
if (compile.status !== 0) process.exit(compile.status ?? 1)

const builtBin = path.join(buildDir, 'wificlock_c3.ino.bin')
if (!fs.existsSync(builtBin)) {
  console.error(`Expected binary not found: ${builtBin}`)
  process.exit(1)
}
const binary = fs.readFileSync(builtBin)
const sha256 = createHash('sha256').update(binary).digest('hex')
const safeVersion = version.replace(/[^a-zA-Z0-9._-]/g, '_')
const fileName = `wificlock_c3-${safeVersion}.bin`

fs.mkdirSync(outDir, { recursive: true })
for (const entry of fs.readdirSync(outDir)) {
  if (entry.endsWith('.bin')) fs.rmSync(path.join(outDir, entry))
}
fs.copyFileSync(builtBin, path.join(outDir, fileName))

const manifest = {
  version,
  file: fileName,
  sha256,
  size: binary.length,
  builtAt: new Date().toISOString(),
  notes:
    process.env.FIRMWARE_NOTES ||
    'Over-the-air update: downloads to the inactive slot, verifies SHA-256 and restarts.',
}
fs.writeFileSync(path.join(outDir, 'manifest.json'), JSON.stringify(manifest, null, 2) + '\n')

console.log('\nPublished OTA assets:')
console.log(`  version : ${version}`)
console.log(`  file    : ${path.relative(repoDir, path.join(outDir, fileName))}`)
console.log(`  size    : ${binary.length} bytes`)
console.log(`  sha256  : ${sha256}`)
console.log('\nNext: npm run build && npx wrangler deploy')
