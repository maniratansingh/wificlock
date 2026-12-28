-- Replace duration-based custom messages with explicit repeat counts.
-- duration_s stays as a legacy column for older firmware during OTA rollout.
ALTER TABLE commands ADD COLUMN repeat_count INTEGER NOT NULL DEFAULT 2;
ALTER TABLE schedules ADD COLUMN repeat_count INTEGER NOT NULL DEFAULT 2;

UPDATE commands SET repeat_count = CASE
  WHEN duration_s <= 20 THEN 1
  WHEN duration_s <= 35 THEN 2
  WHEN duration_s <= 50 THEN 3
  WHEN duration_s <= 70 THEN 4
  ELSE 6
END;

UPDATE schedules SET repeat_count = CASE
  WHEN duration_s <= 20 THEN 1
  WHEN duration_s <= 35 THEN 2
  WHEN duration_s <= 50 THEN 3
  WHEN duration_s <= 70 THEN 4
  ELSE 6
END;
