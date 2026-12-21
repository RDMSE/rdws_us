-- ─── farm_members ────────────────────────────────────────────────────────────
-- Who sees each farm, and with which role (docs/Plano_Acesso_Fazendas.md). An admin sees every
-- farm without a row here. For everyone else the role that counts on a farm is the one of its
-- row, and without a row the farm is out of their reach. The farm domain owns the table: other
-- services ask farm_service (farm.access, farm.memberships) instead of reading it.

CREATE TABLE farm_members (
    farm_id     BIGINT       NOT NULL REFERENCES farms(id) ON DELETE CASCADE,
    user_id     BIGINT       NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    role        user_role    NOT NULL CHECK (role IN ('operator', 'viewer')),
    updated_at  TIMESTAMPTZ  NOT NULL DEFAULT now(),
    updated_by  VARCHAR(255),
    PRIMARY KEY (farm_id, user_id)
);

-- The farms of one user (lists, farm.memberships)
CREATE INDEX idx_farm_members_user_id ON farm_members (user_id);

-- Nobody loses access at the deploy: until now every user saw every farm with their own role.
-- Inactive users too, since deactivating a user keeps their rows: activating them again gives
-- back what they had.
INSERT INTO farm_members (farm_id, user_id, role, updated_by)
SELECT f.id, u.id, u.role, 'V28'
FROM farms f
CROSS JOIN users u
WHERE u.role <> 'admin';
