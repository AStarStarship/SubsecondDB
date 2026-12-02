// Copyright AStarship <https://astarship.net>.
-- SubsecondDb MMO seam tests
-- Tests the hypertable/chunk/compression architecture for MMO workloads
-- Runs as pg_regress or standalone psql against a scratch Postgres

-- ==========================================================--
-- Test 1: subsecondid type creation and I/O
-- ==========================================================--

\set VERBOSITY verbose

-- Create the extension
CREATE EXTENSION IF NOT EXISTS subseconddb;

-- Test subsecondid type creation
SELECT '=== Test 1: subsecondid type ===';

-- Insert with subsecondid type
INSERT INTO player_positions (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 42)'),
    '{"position": {"x": 100.0, "y": 200.0, "z": 50.0}}'
);

-- Test I/O functions
SELECT 'subsecondid out: ' || subsecondid_out(subsecondid_in('0,1,42'));
SELECT 'subsecondid hex send: ' || send(subsecondid_out(subsecondid_in('0,1,42'))::bytea);

-- Test decomposition
SELECT 'Decomposed: seconds=' || (subsecondid_decompose(subsecondid_in('0,1,42'))).*
    FROM (SELECT subsecondid_decompose(subsecondid_in('0,1,42'))) t;

-- ==========================================================--
-- Test 2: Hypertable creation and chunk attachment
-- ==========================================================--

SELECT '=== Test 2: Hypertable creation ===';

-- Create hypertable for player positions
SELECT subseconddb_create_hypertable('player_positions', NULL, TRUE);

-- Verify hypertable
SELECT hypertable_name, has_compression, has_continuous_aggregate
FROM pg_hypertables
WHERE hypertable_name = 'player_positions';

-- Attach chunks (38-day ranges, 2^27 seconds each)
SELECT '=== Attaching chunks ===';
PERFORM subseconddb_attach_chunk('player_positions', 0, 134217728);
PERFORM subseconddb_attach_chunk('player_positions', 134217728, 134217728);
PERFORM subseconddb_attach_chunk('player_positions', 268435456, 134217728);

-- Verify chunks exist
SELECT chunk_name, parent_table
FROM pg_inherits
WHERE parent_table = 'player_positions';

-- ==========================================================--
-- Test 3: Data insertion across chunks
-- ==========================================================--

SELECT '=== Test 3: Data insertion ===';

-- Insert data in different time ranges (different chunks)
INSERT INTO player_positions (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 1)'),
    '{"position": {"x": 10.0, "y": 20.0, "z": 30.0}}'
);

INSERT INTO player_positions (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 134217727, ticker := 5, source_id := 2)'),
    '{"position": {"x": 50.0, "y": 60.0, "z": 70.0}}'
);

INSERT INTO player_positions (subsecondid, data)
VALUES (
    (subsecondid '(seconds_int27 := 268435455, ticker := 10, source_id := 3)'),
    '{"position": {"x": 90.0, "y": 100.0, "z": 110.0}}'
);

-- Query across chunks
SELECT 'Players in first chunk: ' || COUNT(*)
FROM player_positions
WHERE subsecondid.seconds_int27 >= 0 AND subsecondid.seconds_int27 < 134217728;

SELECT 'Players in second chunk: ' || COUNT(*)
FROM player_positions
WHERE subsecondid.seconds_int27 >= 134217728 AND subsecondid.seconds_int27 < 268435456;

-- ==========================================================--
-- Test 4: Compression
-- ==========================================================--

SELECT '=== Test 4: Compression ===';

-- Mark a chunk for compression (older than 30 days = ~2.592e9 seconds)
SELECT subseconddb_compress_chunk('player_positions_chunk_0', 2592000000);

-- Verify compression is recorded
SELECT * FROM chunk_compression_log;

-- ==========================================================--
-- Test 5: Player position summary (continuous aggregate)
-- ==========================================================--

SELECT '=== Test 5: Player position summary ===';

SELECT * FROM subseconddb_player_position_summary(
    'player_positions',
    NOW() - INTERVAL '1 day',
    NOW()
);

-- ==========================================================--
-- Test 6: GIN index search on JSONB data
-- ==========================================================--

SELECT '=== Test 6: GIN index search ===';

-- With GIN index on data column
SELECT subseconddb_create_gin_index('player_positions');

-- Search for players with specific position
SELECT * FROM player_positions
WHERE data @> '{"position": {"x": 100.0}}'::jsonb;

-- ==========================================================--
-- Test 7: Collision ledger
-- ==========================================================--

SELECT '=== Test 7: Collision ledger ===';

-- Record a collision
INSERT INTO collision_ledger (source_id, collision_count, first_collision_subsecondid, last_collision_subsecondid)
VALUES (42, 1, (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 42)'),
        (subsecondid '(seconds_int27 := 0, ticker := 1, source_id := 42)'));

-- Query collision ledger
SELECT * FROM collision_ledger WHERE source_id = 42;

-- ==========================================================--
-- Test 8: Range index on SubsecondId time component
-- ==========================================================--

SELECT '=== Test 8: Range index ===';

-- The time index should be automatically usable
SELECT COUNT(*)
FROM player_positions
WHERE subsecondid.seconds_int27 BETWEEN 0 AND 1000000;

-- ==========================================================--
-- End of seam tests
-- ==========================================================--
