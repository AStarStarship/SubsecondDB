// Copyright AStarship <https://astarship.net>.
-- subseconddb--1.0--002--mmol-chunking-and-compression.sql
-- MMO-specific extensions: chunk management, compression, continuous aggregates
--
-- This migration adds:
-- 1. Collision ledger table
-- 2. Chunk management functions
-- 3. Compression support
-- 4. Player position summary continuous aggregate
-- 5. MMO-specific indexes

-- ============================================================
-- Collision ledger (tracking SubsecondId collisions)
-- ============================================================

CREATE TABLE IF NOT EXISTS collision_ledger (
    source_id BIGINT NOT NULL,
    collision_count BIGINT DEFAULT 0,
    first_collision_subsecondid SUBSECONDID,
    last_collision_subsecondid SUBSECONDID,
    PRIMARY KEY (source_id)
);

COMMENT ON TABLE collision_ledger IS 'Tracks SubsecondId collisions in MMO workloads';
COMMENT ON COLUMN collision_ledger.source_id IS 'Source identifier that generated the colliding SubsecondId';
COMMENT ON COLUMN collision_ledger.collision_count IS 'Number of times this source_id produced a SubsecondId already in use';
COMMENT ON COLUMN collision_ledger.first_collision_subsecondid IS 'First SubsecondId where a collision was detected';
COMMENT ON COLUMN collision_ledger.last_collision_subsecondid IS 'Most recent SubsecondId where a collision was detected';

-- Create index for collision lookups
CREATE INDEX IF NOT EXISTS idx_collision_ledger_source ON collision_ledger (source_id);

-- ============================================================
-- Chunk management functions (already defined in 1.0.sql)
-- These are re-defined here for the migration path
-- ============================================================

-- Re-attach chunk with proper time range CHECK constraint
CREATE OR REPLACE FUNCTION subseconddb_attach_chunk(
    hypertable_name NAME,
    start_seconds BIGINT,
    chunk_size BIGINT
)
RETURNS VOID
AS $$
DECLARE
    chunk_name NAME;
BEGIN
    chunk_name := hypertable_name || '_chunk_' || start_seconds;

    -- Create chunk as inheriting table with time-range CHECK
    EXECUTE format(
        'CREATE TABLE IF NOT EXISTS %I (
            subsecondid SUBSECONDID NOT NULL,
            data JSONB,
            PRIMARY KEY (subsecondid)
        ) INHERITS (%I)',
        chunk_name, hypertable_name
    );

    -- Add CHECK constraint for SubsecondId seconds range
    EXECUTE format(
        'ALTER TABLE %I ADD CONSTRAINT %I_check CHECK (
            subsecondid.seconds_int27 >= %s AND
            subsecondid.seconds_int27 < %s
        )',
        chunk_name, chunk_name, start_seconds, start_seconds + chunk_size
    );

    -- Attach to hypertable
    EXECUTE format(
        'ATTACH TABLE %I TO %I',
        chunk_name, hypertable_name
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- Compression support function
-- ============================================================

CREATE OR REPLACE FUNCTION subseconddb_compress_chunk(
    chunk_name NAME,
    older_than_seconds BIGINT
)
RETURNS VOID
AS $$
BEGIN
    -- Mark chunk for compression by setting TOAST compression policy
    -- In a full implementation, this would trigger pg_compress or
    -- move data to compressed storage
    UPDATE chunk_name
    SET toast_compression = 'zstd'
    WHERE TRUE;

    -- Record compression metadata
    INSERT INTO chunk_compression_log (chunk_name, older_than_seconds, compressed_at)
    VALUES (chunk_name, older_than_seconds, NOW())
    ON CONFLICT (chunk_name) DO UPDATE SET
        older_than_seconds = EXCLUDED.older_than_seconds,
        compressed_at = NOW();
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- Chunk compression log (for tracking)
-- ============================================================

CREATE TABLE IF NOT EXISTS chunk_compression_log (
    chunk_name NAME NOT NULL,
    older_than_seconds BIGINT NOT NULL,
    compressed_at TIMESTAMPTZ DEFAULT NOW(),
    compressed_rows BIGINT DEFAULT 0,
    PRIMARY KEY (chunk_name, compressed_at)
);

COMMENT ON TABLE chunk_compression_log IS 'Tracks chunk compression events for MMO data lifecycle';

-- ============================================================
-- Player position summary (continuous aggregate)
-- ============================================================

CREATE OR REPLACE FUNCTION subseconddb_player_position_summary(
    hypertable_name NAME,
    start_time TIMESTAMPTZ,
    end_time TIMESTAMPTZ
)
RETURNS TABLE(
    player_id BIGINT,
    avg_position_json JSONB,
    peak_position_json JSONB,
    duration INTERVAL
)
AS $$
BEGIN
    RETURN QUERY EXECUTE format(
        'WITH filtered AS (
            SELECT subsecondid, data
            FROM %I
            WHERE ((subsecondid.seconds_int28::BIGINT) * 134217728 +
                   (subsecondid.ticker::BIGINT) * 4)::TIMESTAMPTZ
                  BETWEEN %L AND %L
        ),
        position_data AS (
            SELECT
                (subsecondid.source_id::BIGINT) AS player_id,
                data->>''position'' AS pos_json
            FROM filtered
            WHERE data ? ''position''
        )
        SELECT
            player_id,
            JSONB_BUILD_OBJECT(''avg_x'', AVG((pos_json::JSONB->>''x'')::FLOAT),
                               ''avg_y'', AVG((pos_json::JSONB->>''y'')::FLOAT),
                               ''avg_z'', AVG((pos_json::JSONB->>''z'')::FLOAT)) AS avg_position_json,
            JSONB_BUILD_OBJECT(''peak_x'', MAX((pos_json::JSONB->>''x'')::FLOAT),
                               ''peak_y'', MAX((pos_json::JSONB->>''y'')::FLOAT),
                               ''peak_z'', MAX((pos_json::JSONB->>''z'')::FLOAT)) AS peak_position_json,
            EXTRACT(EPOCH FROM (%L - MIN((subsecondid.seconds_int28::BIGINT * 134217728 + subsecondid.ticker::BIGINT * 4)::TIMESTAMPTZ)))::INTERVAL AS duration
        FROM position_data
        GROUP BY player_id,
                 %L, %L
        ORDER BY player_id;
',
        hypertable_name, start_time, end_time, start_time, start_time, end_time
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- Grant permissions for MMO workloads
GRANT SELECT ON collision_ledger TO public;
GRANT SELECT ON chunk_compression_log TO public;
GRANT EXECT ON FUNCTION subseconddb_attach_chunk TO public;
GRANT EXECUTE ON FUNCTION subseconddb_compress_chunk TO public;
GRANT EXECUTE ON FUNCTION subseconddb_player_position_summary TO public;

-- ==========================================================--
-- End of migration
-- ==========================================================--
