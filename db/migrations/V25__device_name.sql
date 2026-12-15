-- ─── devices.name ────────────────────────────────────────────────────────────
-- Optional, chosen by the user to tell devices apart. Not unique: public_id is what
-- identifies a device. NULL = no name; clients then show the type.

ALTER TABLE devices
    ADD COLUMN name VARCHAR(100)
    CONSTRAINT devices_name_not_blank CHECK (btrim(name) <> '');
