-- Multi-clock support: every ESP32-C3 board identifies itself by MAC (nodeId)
-- and receives every family message independently (broadcast / mirroring).

CREATE TABLE IF NOT EXISTS clock_nodes (
  id TEXT PRIMARY KEY,              -- normalized board MAC, e.g. 14:63:93:94:0d:f0
  device_id TEXT NOT NULL,          -- family clock group (hall-clock)
  firmware TEXT,
  rssi INTEGER,
  heap INTEGER,
  uptime_s INTEGER,
  state TEXT,
  current_text TEXT,
  last_seen_at INTEGER,
  created_at INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_clock_nodes_device ON clock_nodes (device_id, last_seen_at DESC);

CREATE TABLE IF NOT EXISTS clock_deliveries (
  command_id TEXT NOT NULL,
  node_id TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'delivered',
  delivered_at INTEGER NOT NULL,
  completed_at INTEGER,
  PRIMARY KEY (command_id, node_id)
);

CREATE INDEX IF NOT EXISTS idx_clock_deliveries_node ON clock_deliveries (node_id, command_id);
