-- OTA tracking: requested -> (device downloads/flashes) -> done | failed
ALTER TABLE devices ADD COLUMN ota_status TEXT;
ALTER TABLE devices ADD COLUMN ota_target TEXT;
