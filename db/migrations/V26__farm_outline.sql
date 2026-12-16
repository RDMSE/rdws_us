-- ─── outlines in several parts, and for farms ────────────────────────────────
-- An outline is a polygon or, when a road or a stream splits the land, several. Stored as it
-- was sent: one polygon stays a POLYGON, so the outlines already here don't change.

ALTER TABLE fields
    ALTER COLUMN geometry TYPE GEOMETRY(GEOMETRY, 4326),
    ADD CONSTRAINT fields_geometry_polygons
        CHECK (GeometryType(geometry) IN ('POLYGON', 'MULTIPOLYGON'));

-- area is in hectares, as in fields. location stays a point of its own (the farm's seat).
ALTER TABLE farms
    ADD COLUMN area NUMERIC(12, 4),
    ADD COLUMN geometry GEOMETRY(GEOMETRY, 4326)
        CONSTRAINT farms_geometry_polygons
        CHECK (GeometryType(geometry) IN ('POLYGON', 'MULTIPOLYGON'));

CREATE INDEX idx_farms_geometry ON farms USING GIST (geometry);
