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
    UNIQUE (tank_id, metric, source_id, recorded_at)  -- makes device retries idempotent
);
CREATE INDEX IF NOT EXISTS idx_meas_lookup ON measurements (tank_id, metric, recorded_at);
CREATE TABLE IF NOT EXISTS care_events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    tank_id INTEGER NOT NULL REFERENCES tanks(id) ON DELETE CASCADE,
    event_type TEXT NOT NULL,
    amount_percent REAL,
    notes TEXT,
    occurred_at TEXT NOT NULL,
    created_at TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_care_lookup ON care_events (tank_id, occurred_at);
"""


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
        conn.commit()
    finally:
        conn.close()


def get_conn() -> Iterator[sqlite3.Connection]:
    conn = connect()
    try:
        yield conn
    finally:
        conn.close()
