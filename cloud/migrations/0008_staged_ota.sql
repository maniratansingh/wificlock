-- Staged OTA rollout: verify each clock on the target firmware before moving on.
-- clock_nodes.ota_verified_version records the firmware version this board has
-- passed health checks on (firmware match + known state + heap + stable uptime).
-- devices.ota_canary is the single board currently offered the update.
ALTER TABLE clock_nodes ADD COLUMN ota_verified_version TEXT;
ALTER TABLE devices ADD COLUMN ota_canary TEXT;
