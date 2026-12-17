-- ─── devices.location_manual ─────────────────────────────────────────────────
-- Whether someone set the position through the API. It then stays: what the device sends later
-- doesn't replace it, until it is cleared (enforced where it's written). The positions already
-- here keep being replaced by what the device sends. Means nothing while location is NULL.

ALTER TABLE devices
    ADD COLUMN location_manual BOOLEAN NOT NULL DEFAULT false;
