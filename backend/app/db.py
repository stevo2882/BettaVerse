import os
import sqlite3
from collections.abc import Iterator

SCHEMA = """
CREATE TABLE IF NOT EXISTS tanks (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL UNIQUE,
    volume_gallons REAL,
    notes TEXT,
    created_at TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS measurements (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    tank_id INTEGER NOT NULL REFERENCES tanks(id) ON DELETE CASCADE,
    metric TEXT NOT NULL,
    value REAL NOT NULL,
    unit TEXT NOT NULL,
    source_type TEXT NOT NULL,   -- sensor | manual | import
    source_id TEXT NOT NULL,     -- e.g. guition-esp32s3-01, api-master-kit
    status TEXT NOT NULL,        -- ok | warning | alert
    recorded_at TEXT NOT NULL,   -- UTC ISO-8601
    received_at TEXT NOT NULL,
    notes TEXT,
    client_ref TEXT,             -- device-chosen id; makes clockless retries idempotent
    UNIQUE (tank_id, metric, source_id, recorded_at)  -- makes timestamped retries idempotent
);
CREATE INDEX IF NOT EXISTS idx_meas_lookup ON measurements (tank_id, metric, recorded_at);
CREATE TABLE IF NOT EXISTS care_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    tank_id INTEGER NOT NULL REFERENCES tanks(id) ON DELETE CASCADE,
    event_type TEXT NOT NULL,
    amount_percent REAL,
    notes TEXT,
    occurred_at TEXT NOT NULL,
    created_at TEXT NOT NULL,
    client_ref TEXT
);
CREATE INDEX IF NOT EXISTS idx_care_lookup ON care_events (tank_id, occurred_at);
"""

# Run after SCHEMA and the column migration below, so older databases get them too.
INDEXES = """
CREATE UNIQUE INDEX IF NOT EXISTS uq_meas_client_ref
    ON measurements (tank_id, source_id, client_ref) WHERE client_ref IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS uq_care_client_ref
    ON care_events (tank_id, client_ref) WHERE client_ref IS NOT NULL;
"""

# Columns added after the first release: (table, column, type). Existing databases
# are upgraded in place by init_db; new ones get them from SCHEMA.
ADDED_COLUMNS = [
    ("measurements", "client_ref", "TEXT"),
    ("care_events", "client_ref", "TEXT"),
]


def db_path() -> str:
    return os.environ.get("AQUARIUM_DB", "aquarium.db")


def connect(path: str | None = None) -> sqlite3.Connection:
    conn = sqlite3.connect(path or db_path())
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON")
    conn.execute("PRAGMA journal_mode = WAL")
    return conn


def init_db(path: str | None = None) -> None:
    conn = connect(path)
    try:
        conn.executescript(SCHEMA)
        for table, column, ctype in ADDED_COLUMNS:
            have = {r["name"] for r in conn.execute(f"PRAGMA table_info({table})")}
            if column not in have:
                conn.execute(f"ALTER TABLE {table} ADD COLUMN {column} {ctype}")
        conn.executescript(INDEXES)
        conn.commit()
    finally:
        conn.close()


def get_conn() -> Iterator[sqlite3.Connection]:
    conn = connect()
    try:
        yield conn
    finally:
        conn.close()
