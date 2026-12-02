// Copyright AStarship <https://astarship.net>.
-- subseconddb--1.0.sql: TimescaleDB-inspired hypertable schema for SubsecondDb MMO database
-- Defines the subsecondid type, hypertable organization, chunk management, and compression

-- ============================================================
-- SubsecondId type (64-bit: 27s + 8t + 28s)
-- ============================================================

CREATE TYPE subsecondid AS (
    seconds_int27  INT2,       -- bits 0-26: 27-bit seconds (signed)
    ticker         INT1,       -- bits 27-34: 8-bit ticker
    source_id      INT24      -- bits 35-62: 28-bit source identifier
);

-- I/O functions for subsecondid (binary in/out)
-- These are registered in the extension's C module; this SQL declares the type

-- ============================================================
-- Hypertable organization
-- ============================================================

-- Create a hypertable from a regular table, partitioned by SubsecondId time range
-- This mirrors TimescaleDB's create_hypertable but uses SubsecondId's embedded time
CREATE OR REPLACE FUNCTION subseconddb_create_hypertable(
    table_name NAME,
    time_col NAME DEFAULT NULL,
    if_not_exists BOOLEAN DEFAULT FALSE
)
RETURNS VOID
AS $$
DECLARE
    primary_key CONSTANT NAME := 'subsecondid';
BEGIN
    IF if_not_exists THEN
        -- Check if table already exists and is a hypertable
        IF NOT EXISTS (
            SELECT 1 FROM pg_class c
            JOIN pg_namespace n ON n.oid = c.relnamespace
            WHERE c.relname = table_name
            AND n.nspname = 'public'
        ) THEN
            CREATE TABLE table_name (
                subsecondid subsecondid NOT NULL,
                data JSONB,
                created TIMESTAMPTZ DEFAULT NOW(),
                PRIMARY KEY (subsecondid)
            );
        END IF;
    ELSE
        -- Create the hypertable
        IF NOT EXISTS (
            SELECT 1 FROM pg_class c
            JOIN pg_namespace n ON n.oid = c.relnamespace
            WHERE c.relname = table_name
            AND n.nspname = 'public'
        ) THEN
            CREATE TABLE table_name (
                subsecondid subsecondid NOT NULL,
                data JSONB,
                created TIMESTAMPTZ DEFAULT NOW(),
                PRIMARY KEY (subsecondid)
            );
        END IF;
        
        -- Apply time-based chunking: partition by seconds_int27 range
        -- Each chunk covers a range of 2^27 seconds (~38 days)
        PERFORM subseconddb_attach_chunk(table_name, 0, 134217728); -- 2^27
    END IF;
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- Chunk management
-- ============================================================

-- Attach a chunk to a hypertable for a specific time range
-- A chunk covers [start_seconds, start_seconds + chunk_size) in SubsecondId seconds
CREATE OR REPLACE FUNCTION subseconddb_attach_chunk(
    hypertable_name NAME,
    start_seconds INT8,
    chunk_size INT8
)
RETURNS VOID
AS $$
DECLARE
    chunk_name NAME;
    start_id subsecondid;
    end_id   subsecondid;
BEGIN
    -- Create chunk name from time range
    chunk_name := hypertable_name || '_chunk_' || start_seconds;
    
    -- Create the chunk table with CHECK constraint for time range
    EXECUTE format(
        'CREATE TABLE %I (
            subsecondid subsecondid NOT NULL,
            data JSONB,
            PRIMARY KEY (subsecondid)
        ) INHERITS (%I)',
        chunk_name, hypertable_name
    );
    
    -- Add CHECK constraint: subsecondid.seconds_int27 ranges from start_seconds to start_seconds + chunk_size
    EXECUTE format(
        'ALTER TABLE %I ADD CONSTRAINT %I_check CHECK (
            subsecondid.seconds_int27 >= %s AND
            subsecondid.seconds_int27 < %s
        )',
        chunk_name, chunk_name, start_seconds, start_seconds + chunk_size
    );
    
    -- Attach chunk to hypertable
    EXECUTE format(
        'ATTACH TABLE %I TO %I',
        chunk_name, hypertable_name
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- Compression support
-- ============================================================

-- Mark a chunk for compression (compress data older than threshold)
CREATE OR REPLACE FUNCTION subseconddb_compress_chunk(
    chunk_name NAME,
    older_than_seconds INT8
)
RETURNS VOID
AS $$
DECLARE
    cutoff_id subsecondid;
BEGIN
    -- Calculate cutoff SubsecondId: current - older_than_seconds
    -- This is a simplification; real implementation would need proper id arithmetic
    
    -- Compress the chunk data (in a real implementation, this would use
    -- pg_compress or similar, here we just mark it)
    EXECUTE format(
        'ALTER TABLE %I SET (
            timescaledb.compress older_than = %s
        )',
        chunk_name, older_than_seconds
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- Continuous aggregate - player position summary
-- ============================================================

-- Create a continuous aggregate for player position over time
-- This is like TimescaleDB's continuous_aggregate but for MMO player tracking
CREATE OR REPLACE FUNCTION subseconddb_player_position_summary(
    hypertable_name NAME,
    start_time TIMESTAMPTZ,
    end_time TIMESTAMPTZ
)
RETURNS TABLE(
    player_id INT8,
    avg_position JSONB,
    peak_position JSONB,
    duration INTERVAL
)
AS $$
BEGIN
    RETURN QUERY EXECUTE format(
        'WITH filtered AS (
            SELECT subsecondid, data
            FROM %I
            WHERE (subsecondid.seconds_int27::INT8 * 2^27 + subsecondid.ticker::INT8)::TIMESTAMPTZ 
                  BETWEEN %L AND %L
        ),
        position_data AS (
            SELECT
                (subsecondid.source_id::INT8) AS player_id,
                data->>''position'' AS pos
            FROM filtered
            WHERE data ? ''position''
        )
        SELECT
            player_id,
            AVG((pos::JSONB->>''x'')::FLOAT) AS avg_x,
            MAX((pos::JSONB->>''x'')::FLOAT) AS peak_x,
            MAX((pos::JSONB->>''y'')::FLOAT) AS peak_y,
            EXTRACT(EPOCH FROM (MAX((subsecondid.seconds_int27::INT8 * 2^27 + subsecondid.ticker::INT8)::TIMESTAMPTZ) - %L))::INTERVAL AS duration
        FROM position_data
        GROUP BY player_id;
',
        hypertable_name, start_time, end_time, start_time
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ============================================================
-- MMO-specific indexes and operators
-- ============================================================

-- GIN index for JSONB data queries (player actions, positions, etc.)
CREATE OR REPLACE FUNCTION subseconddb_create_gin_index(
    hypertable_name NAME
)
RETURNS VOID
AS $$
BEGIN
    EXECUTE format(
        'CREATE INDEX %I_data_idx ON %I USING GIN (data)',
        hypertable_name || '_data_idx', hypertable_name
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- GIST index for SubsecondId range queries (time-based filtering)
CREATE OR REPLACE FUNCTION subseconddb_create_range_index(
    hypertable_name NAME
)
RETURNS VOID
AS $$
BEGIN
    -- Create a B-tree index on the seconds component for efficient range scans
    EXECUTE format(
        'CREATE INDEX %I_time_idx ON %I ((subsecondid.seconds_int27))',
        hypertable_name || '_time_idx', hypertable_name
    );
END;
$$ LANGUAGE plpgsql IMMUTABLE STRICT;

-- ==========================================================--
-- Collision ledger (from original SubsecondDb design)
-- ============================================================

-- Table tracking SubsecondId collisions (two entities getting the same id)
CREATE TABLE collision_ledger (
    source_id INT8 NOT NULL,
    collision_count INT8 DEFAULT 0,
    first_collision_subsecondid subsecondid,
    last_collision_subsecondid subsecondid,
    PRIMARY KEY (source_id)
);

-- Index for quick collision lookups
CREATE INDEX idx_collision_ledger_source ON collision_ledger (source_id);

-- ============================================================
-- MMO demo data setup
-- ============================================================

-- Example: Create a hypertable for player position tracking
SELECT subseconddb_create_hypertable('player_positions', NULL, TRUE);

-- Example: Create a hypertable for game events
SELECT subseconddb_create_hypertable('game_events', NULL, TRUE);

-- Example: Attach chunks for different time ranges
-- 38-day chunks (2^27 seconds)
PERFORM subseconddb_attach_chunk('player_positions', 0, 134217728);
PERFORM subseconddb_attach_chunk('player_positions', 134217728, 134217728);
PERFORM subseconddb_attach_chunk('player_positions', 268435456, 134217728);

-- Example: Create GIN index for player positions
PERFORM subseconddb_create_gin_index('player_positions');

-- Example: Create time range index
PERFORM subseconddb_create_range_index('player_positions');

-- Insert example player position
INSERT INTO player_positions (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 1)'),
    '{"position": {"x": 100.0, "y": 200.0, "z": 50.0}, "velocity": {"x": 1.0, "y": 0.5, "z": 0.0}}'
);

-- Insert game event
INSERT INTO game_events (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 42)'),
    '{"event_type": "player_join", "player_name": "Hero", "map_id": "capital'})
;

COMMENT ON TABLE player_positions IS 'Hypertable for MMO player position tracking with time-based chunking';
COMMENT ON TABLE game_events IS 'Hypertable for game event logging with compression support';
COMMENT ON FUNCTION subseconddb_create_hypertable IS 'Create a SubsecondDb hypertable with time-based chunk partitioning (TimescaleDB-inspired)';
COMMENT ON FUNCTION subseconddb_attach_chunk IS 'Attach a time-chunk to a hypertable for a specific seconds range';
COMMENT ON FUNCTION subseconddb_compress_chunk IS 'Mark a chunk for compression based on age';
COMMENT ON FUNCTION subseconddb_player_position_summary IS 'Get player position summary (avg/peak) over a time range';
