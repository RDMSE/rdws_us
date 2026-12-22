-- ─── farm_role ───────────────────────────────────────────────────────────────
-- A farm member's role (docs/Plano_Acesso_Fazendas.md, "Dono da fazenda"): an owner is an operator
-- who also manages the farm's members. A type of its own, apart from user_role, so that 'owner' is
-- never a valid users.role, where it means nothing. The type holds the rule the CHECK of V28 held.
-- Nobody becomes an owner here: an admin names them.

CREATE TYPE farm_role AS ENUM ('owner', 'operator', 'viewer');

ALTER TABLE farm_members DROP CONSTRAINT farm_members_role_check;
ALTER TABLE farm_members ALTER COLUMN role TYPE farm_role USING role::text::farm_role;
