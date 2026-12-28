-- Family birthdays + no-login mode.
-- Authentication is intentionally not handled here; put the deployed app behind
-- Cloudflare Access (or another edge gate) when it is ready to be private.

CREATE TABLE IF NOT EXISTS birthdays (
  id TEXT PRIMARY KEY,
  name TEXT NOT NULL,
  day INTEGER NOT NULL,
  month INTEGER NOT NULL,
  created_at INTEGER NOT NULL
);

INSERT OR IGNORE INTO birthdays (id, name, day, month, created_at) VALUES
  ('b_papa',          'Papa',          24,  4, CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('b_mummy',         'Mummy',         14,  5, CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('b_khushboo_didi', 'Khushboo Didi', 25,  5, CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('b_swati',         'Swati',         14,  6, CAST(strftime('%s', 'now') AS INTEGER) * 1000),
  ('b_manshu',        'Manshu',        12, 11, CAST(strftime('%s', 'now') AS INTEGER) * 1000);
