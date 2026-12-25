-- bench.openrts.dev's D1 database (README.md). Safe to run again: every
-- table and index is made only when missing.
--
-- Nothing personal is kept: no IP address (not even hashed), no machine
-- name, no paths. A result is what the game's upload (openrts-bench-upload/1:
-- its result file with the frames in bins) holds, an optional nick the
-- player typed, and the hash of its delete token.

-- A result: what the lists and the filters need, in columns; the page's
-- data (the upload, its bins as the graphs' columns) as JSON.
CREATE TABLE IF NOT EXISTS results (
    id                 TEXT PRIMARY KEY,       -- "2026-12-20-k7x2q": the upload's UTC date + 5 base32 characters
    created_at         INTEGER NOT NULL,       -- the upload, unix seconds (UTC)
    kind               TEXT NOT NULL,          -- normal | full
    scene              TEXT NOT NULL,          -- uspensk-flight
    version            TEXT NOT NULL,          -- openRTS's, "0.75.1"
    run_date           TEXT NOT NULL,          -- the game's local "YYYY-MM-DD HH:MM" of the run
    measure_s          INTEGER NOT NULL,       -- each part's measure
    nick               TEXT,                   -- optional, sanitised (letters, digits, spaces, - _)
    cpu                TEXT NOT NULL,
    processors         INTEGER NOT NULL,
    ram_mb             INTEGER NOT NULL,
    os                 TEXT NOT NULL,
    gpu                TEXT NOT NULL,
    api                TEXT NOT NULL,
    driver             TEXT NOT NULL,
    vram_mb            INTEGER NOT NULL,
    width              INTEGER NOT NULL,       -- the first part's
    height             INTEGER NOT NULL,
    renderer           TEXT NOT NULL,          -- the first part's: rts | new
    preset             TEXT NOT NULL,
    aa                 TEXT NOT NULL,
    fps                REAL NOT NULL,          -- normal: its own; full: the lowest part's
    fps_high           REAL NOT NULL,          -- normal: the same; full: the highest part's
    low1               REAL NOT NULL,          -- normal: its own; full: the lowest part's
    segments           INTEGER NOT NULL,
    frames_total       INTEGER NOT NULL,
    raw_bytes          INTEGER NOT NULL,       -- the JSON's size as uploaded (unpacked)
    page               TEXT NOT NULL,          -- the page's data (JSON)
    delete_hash        TEXT NOT NULL,          -- SHA-256 (hex) of the delete token; the token itself is not kept
    discord_at         INTEGER,                -- when it was posted to Discord (the posts' cap a minute)
    discord_message_id TEXT                    -- the post, deleted with the result
);
CREATE INDEX IF NOT EXISTS results_created ON results (created_at DESC);
CREATE INDEX IF NOT EXISTS results_gpu ON results (gpu, created_at DESC);
CREATE INDEX IF NOT EXISTS results_version ON results (version, created_at DESC);
CREATE INDEX IF NOT EXISTS results_discord ON results (discord_at);

-- A result's parts (the ordinary benchmark: one, segment ''; the full one:
-- rts, new-low ... new-watt_burning): ready for comparisons across results
-- (the same part on different video cards).
CREATE TABLE IF NOT EXISTS segments (
    result_id     TEXT NOT NULL REFERENCES results (id) ON DELETE CASCADE,
    idx           INTEGER NOT NULL,
    segment       TEXT NOT NULL,
    renderer      TEXT NOT NULL,
    preset        TEXT NOT NULL,
    aa            TEXT NOT NULL,
    hdr           INTEGER NOT NULL,
    width         INTEGER NOT NULL,
    height        INTEGER NOT NULL,
    frames        INTEGER NOT NULL,
    fps           REAL NOT NULL,
    low1          REAL NOT NULL,
    low01         REAL NOT NULL,
    p50_ms        REAL NOT NULL,
    p95_ms        REAL NOT NULL,
    p99_ms        REAL NOT NULL,
    worst_ms      REAL NOT NULL,
    cpu_ms        REAL NOT NULL,
    gpu_ms        REAL NOT NULL,
    vram_peak_mb  INTEGER NOT NULL,
    PRIMARY KEY (result_id, idx)
);
CREATE INDEX IF NOT EXISTS segments_compare ON segments (segment, renderer, preset, fps);

-- The uploaded JSON as it came (gzip), in pieces under D1's 2 MB a row:
-- GET /r/<id>.json gives it back unpacked.
CREATE TABLE IF NOT EXISTS raw_chunks (
    result_id  TEXT NOT NULL REFERENCES results (id) ON DELETE CASCADE,
    part       INTEGER NOT NULL,
    data       BLOB NOT NULL,
    PRIMARY KEY (result_id, part)
);
