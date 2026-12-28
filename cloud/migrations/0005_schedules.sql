-- Daily scheduled messages (displayed automatically by the clock at a chosen IST time)
CREATE TABLE IF NOT EXISTS schedules (
  id TEXT PRIMARY KEY,
  device_id TEXT NOT NULL,
  text TEXT NOT NULL,
  hour INTEGER NOT NULL,
  minute INTEGER NOT NULL,
  days_mask INTEGER NOT NULL DEFAULT 127, -- bit 0 = Sunday ... bit 6 = Saturday
  duration_s INTEGER NOT NULL DEFAULT 30,
  enabled INTEGER NOT NULL DEFAULT 1,
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_schedules_device ON schedules (device_id, hour, minute);
