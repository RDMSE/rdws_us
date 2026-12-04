-- OTA phase 8 (docs/Plano_OTA.md O17): rollout waves. One image, an ordered list of waves of devices;
-- the first is the canary. A wave goes out only by an admin's release, which sets the target of each
-- of its devices (set_firmware_target, V23); the per-device permission (ota_enabled) stays apart.
-- Owned by firmware_service. Whether the next wave may go out (every device of the released waves
-- applied for the soak, no rejection) is decided by firmware_service, which knows what the stations
-- declared; these functions only keep the writes consistent.

CREATE TABLE firmware_rollouts (
    id           BIGINT PRIMARY KEY GENERATED ALWAYS AS IDENTITY,
    public_id    UUID         NOT NULL DEFAULT gen_random_uuid() UNIQUE,
    image_id     BIGINT       NOT NULL REFERENCES firmware_images (id),
    allow_bench  BOOLEAN      NOT NULL DEFAULT false,                                -- O15
    soak_seconds INTEGER      NOT NULL DEFAULT 86400 CHECK (soak_seconds >= 0),
    -- active until stopped (a rejection, or an admin) or done (every device of the last wave
    -- applied); both are final
    state        VARCHAR(16)  NOT NULL DEFAULT 'active'
                 CHECK (state IN ('active', 'stopped', 'done')),
    stop_reason  TEXT,
    ended_at     TIMESTAMPTZ,
    ended_by     VARCHAR(255),
    created_at   TIMESTAMPTZ  NOT NULL DEFAULT now(),
    created_by   VARCHAR(255) NOT NULL
);

CREATE TABLE firmware_rollout_waves (
    rollout_id  BIGINT  NOT NULL REFERENCES firmware_rollouts (id) ON DELETE CASCADE,
    ordinal     INTEGER NOT NULL CHECK (ordinal > 0), -- 1 = the canary
    released_at TIMESTAMPTZ,
    released_by VARCHAR(255),
    PRIMARY KEY (rollout_id, ordinal)
);

CREATE TABLE firmware_rollout_devices (
    rollout_id BIGINT  NOT NULL,
    ordinal    INTEGER NOT NULL,
    device_id  BIGINT  NOT NULL REFERENCES device_firmware (device_id) ON DELETE CASCADE,
    PRIMARY KEY (rollout_id, device_id),
    FOREIGN KEY (rollout_id, ordinal) REFERENCES firmware_rollout_waves (rollout_id, ordinal)
        ON DELETE CASCADE
);

CREATE INDEX idx_firmware_rollout_devices_device ON firmware_rollout_devices (device_id);
CREATE INDEX idx_firmware_rollouts_image ON firmware_rollouts (image_id);

-- Creates a rollout of p_image_id with p_waves = [[device_id, ...], ...] (internal ids, in wave
-- order) and returns its public id. Nothing is released. Refused (check_violation) when the image
-- is withdrawn, a wave is empty, a device repeats, or a device is in another active rollout: the
-- devices are locked first, so two creations can't both take the same device.
CREATE FUNCTION create_firmware_rollout(p_image_id BIGINT, p_allow_bench BOOLEAN,
                                        p_soak_seconds INTEGER, p_waves JSONB, p_by VARCHAR)
RETURNS UUID AS $$
DECLARE
    v_rollout BIGINT;
    v_public  UUID;
    v_wave    JSONB;
    v_ordinal INTEGER := 0;
    v_busy    BIGINT;
BEGIN
    IF jsonb_typeof(p_waves) <> 'array' OR jsonb_array_length(p_waves) = 0 THEN
        RAISE EXCEPTION 'a rollout needs at least one wave' USING ERRCODE = 'check_violation';
    END IF;
    IF EXISTS (SELECT 1 FROM jsonb_array_elements(p_waves) w
               WHERE jsonb_typeof(w) <> 'array' OR jsonb_array_length(w) = 0) THEN
        RAISE EXCEPTION 'every wave needs at least one device' USING ERRCODE = 'check_violation';
    END IF;
    IF (SELECT count(*) FROM jsonb_array_elements(p_waves) w, jsonb_array_elements_text(w) d)
       <> (SELECT count(DISTINCT d) FROM jsonb_array_elements(p_waves) w,
                                         jsonb_array_elements_text(w) d) THEN
        RAISE EXCEPTION 'a device is in more than one wave' USING ERRCODE = 'check_violation';
    END IF;
    IF EXISTS (SELECT 1 FROM firmware_images WHERE id = p_image_id AND withdrawn_at IS NOT NULL) THEN
        RAISE EXCEPTION 'image % is withdrawn', p_image_id USING ERRCODE = 'check_violation';
    END IF;

    -- In id order, so concurrent creations lock in the same order
    PERFORM 1 FROM device_firmware
    WHERE device_id IN (SELECT d::BIGINT FROM jsonb_array_elements(p_waves) w,
                                              jsonb_array_elements_text(w) d)
    ORDER BY device_id FOR UPDATE;

    SELECT rd.device_id INTO v_busy
    FROM firmware_rollout_devices rd
    JOIN firmware_rollouts r ON r.id = rd.rollout_id
    WHERE r.state = 'active'
      AND rd.device_id IN (SELECT d::BIGINT FROM jsonb_array_elements(p_waves) w,
                                                 jsonb_array_elements_text(w) d)
    LIMIT 1;
    IF v_busy IS NOT NULL THEN
        RAISE EXCEPTION 'device % is in another active rollout', v_busy
            USING ERRCODE = 'check_violation';
    END IF;

    INSERT INTO firmware_rollouts (image_id, allow_bench, soak_seconds, created_by)
    VALUES (p_image_id, p_allow_bench, p_soak_seconds, p_by)
    RETURNING id, public_id INTO v_rollout, v_public;

    FOR v_wave IN SELECT value FROM jsonb_array_elements(p_waves) WITH ORDINALITY ORDER BY ordinality
    LOOP
        v_ordinal := v_ordinal + 1;
        INSERT INTO firmware_rollout_waves (rollout_id, ordinal) VALUES (v_rollout, v_ordinal);
        INSERT INTO firmware_rollout_devices (rollout_id, ordinal, device_id)
        SELECT v_rollout, v_ordinal, d::BIGINT FROM jsonb_array_elements_text(v_wave) d;
    END LOOP;

    RETURN v_public;
END;
$$ LANGUAGE plpgsql;

-- Releases wave p_ordinal of an active rollout: marks it released and sets the rollout's image as
-- the target of each of its devices. p_ordinal is the wave the caller checked: refused
-- (check_violation) when the rollout isn't active or that isn't its next wave any more (another
-- release, or a stop, came first). The rollout row is locked for the whole release.
CREATE FUNCTION release_firmware_rollout_wave(p_rollout_id BIGINT, p_ordinal INTEGER, p_by VARCHAR)
RETURNS VOID AS $$
DECLARE
    v_state   VARCHAR;
    v_image   BIGINT;
    v_bench   BOOLEAN;
    v_next    INTEGER;
    v_device  BIGINT;
BEGIN
    SELECT state, image_id, allow_bench INTO v_state, v_image, v_bench
    FROM firmware_rollouts WHERE id = p_rollout_id FOR UPDATE;
    IF v_state IS NULL THEN
        RAISE EXCEPTION 'rollout % not found', p_rollout_id USING ERRCODE = 'no_data_found';
    END IF;
    IF v_state <> 'active' THEN
        RAISE EXCEPTION 'rollout % is %', p_rollout_id, v_state USING ERRCODE = 'check_violation';
    END IF;

    SELECT min(ordinal) INTO v_next FROM firmware_rollout_waves
    WHERE rollout_id = p_rollout_id AND released_at IS NULL;
    IF v_next IS DISTINCT FROM p_ordinal THEN
        RAISE EXCEPTION 'wave % of rollout % is not the next one', p_ordinal, p_rollout_id
            USING ERRCODE = 'check_violation';
    END IF;

    UPDATE firmware_rollout_waves SET released_at = now(), released_by = p_by
    WHERE rollout_id = p_rollout_id AND ordinal = p_ordinal;

    FOR v_device IN SELECT device_id FROM firmware_rollout_devices
                    WHERE rollout_id = p_rollout_id AND ordinal = p_ordinal ORDER BY device_id
    LOOP
        PERFORM set_firmware_target(v_device, v_image, v_bench, p_by);
    END LOOP;
END;
$$ LANGUAGE plpgsql;
