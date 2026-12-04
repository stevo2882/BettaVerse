"""Backend side of the firmware contract: docs/contract/*.json.

The firmware's host tests (firmware/tests) check the same files from the other side,
so a change on either side that breaks the touchscreen fails a test.
"""
import json
import sqlite3
from datetime import datetime, timedelta, timezone
from pathlib import Path

CONTRACT = Path(__file__).resolve().parents[2] / "docs" / "contract"


def fixture(name):
    return json.loads((CONTRACT / name).read_text())


def shape(v):
    """JSON structure with values replaced by their JSON type."""
    if isinstance(v, dict):
        return {k: shape(x) for k, x in v.items()}
    if isinstance(v, bool):
        return "bool"
    if isinstance(v, (int, float)):
        return "number"
    if v is None:
        return "null"
    return type(v).__name__


def ago(seconds):
    return (datetime.now(timezone.utc) - timedelta(seconds=seconds)).isoformat()


def test_summary_matches_fixture(client, tank_id):
    want = fixture("summary_ok.json")
    assert tank_id == want["tank_id"]
    for metric, m in want["metrics"].items():
        r = client.post("/readings", json={
            "tank_id": tank_id, "metric": metric, "value": m["value"],
            "source_type": m["source_type"], "source_id": "contract-test",
            "recorded_at": ago(m["age_seconds"])})
        assert r.status_code == 201, r.text
    client.post("/care-events", json={
        "tank_id": tank_id, "event_type": "water_change",
        "occurred_at": ago(want["last_water_change_age_seconds"])})

    got = client.get(f"/tanks/{tank_id}/summary").json()
    assert shape(got) == shape(want)
    assert got["overall_status"] == want["overall_status"]
    for metric, m in want["metrics"].items():
        g = got["metrics"][metric]
        assert (g["value"], g["unit"], g["status"], g["source_type"]) == \
               (m["value"], m["unit"], m["status"], m["source_type"]), metric
        assert abs(g["age_seconds"] - m["age_seconds"]) <= 5
    assert abs(got["last_water_change_age_seconds"] - want["last_water_change_age_seconds"]) <= 5


def test_summary_empty_matches_fixture(client, tank_id):
    want = fixture("summary_empty.json")
    got = client.get(f"/tanks/{tank_id}/summary").json()
    assert got == {**want, "tank_id": tank_id}


def test_reading_fixture_accepted_and_retry_is_noop(client, tank_id):
    body = {**fixture("reading_post.json"), "tank_id": tank_id}
    assert "recorded_at" not in body   # the device has no clock
    a = client.post("/readings", json=body)
    b = client.post("/readings", json=body)
    assert a.status_code == b.status_code == 201
    assert a.json()["id"] == b.json()["id"]
    assert a.json()["value"] == body["value"] and a.json()["unit"] == "pH"
    assert len(client.get(f"/tanks/{tank_id}/readings").json()) == 1


def test_reading_client_ref_scope(client, tank_id):
    body = {**fixture("reading_post.json"), "tank_id": tank_id}
    client.post("/readings", json=body)
    client.post("/readings", json={**body, "client_ref": "1a2b3c4d-9"})       # new save
    client.post("/readings", json={**body, "source_id": "another-device"})    # other device
    assert len(client.get(f"/tanks/{tank_id}/readings").json()) == 3


def test_quick_server_stamped_saves_both_stored(client, tank_id):
    """Two different saves within a second (e.g. fixing a typo) must not merge."""
    body = {**fixture("reading_post.json"), "tank_id": tank_id}
    del body["client_ref"]
    client.post("/readings", json={**body, "value": 7.0})
    client.post("/readings", json={**body, "value": 7.1})
    rows = client.get(f"/tanks/{tank_id}/readings").json()
    assert sorted(r["value"] for r in rows) == [7.0, 7.1]
    assert rows[0]["value"] == 7.1   # newest first, even within the same second


def test_reading_without_client_ref_still_works(client, tank_id):
    body = {**fixture("reading_post.json"), "tank_id": tank_id}
    del body["client_ref"]
    assert client.post("/readings", json=body).status_code == 201
    assert client.post("/readings", json={**body, "client_ref": ""}).status_code == 422


def test_care_fixture_accepted_and_retry_is_noop(client, tank_id):
    body = {**fixture("care_post.json"), "tank_id": tank_id}
    a = client.post("/care-events", json=body)
    b = client.post("/care-events", json=body)
    assert a.status_code == b.status_code == 201
    assert a.json()["id"] == b.json()["id"]
    assert a.json()["amount_percent"] == 25
    client.post("/care-events", json={**body, "client_ref": "1a2b3c4d-10"})
    assert len(client.get(f"/tanks/{tank_id}/care-events").json()) == 2


def test_care_without_client_ref_not_deduplicated(client, tank_id):
    body = {"tank_id": tank_id, "event_type": "feeding"}
    client.post("/care-events", json=body)
    client.post("/care-events", json=body)
    assert len(client.get(f"/tanks/{tank_id}/care-events").json()) == 2


def test_existing_database_is_upgraded(tmp_path, monkeypatch):
    """A database created before client_ref existed keeps its data and gains the column."""
    path = tmp_path / "old.db"
    old = sqlite3.connect(path)
    old.executescript("""
        CREATE TABLE tanks (id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL UNIQUE,
            volume_gallons REAL, notes TEXT, created_at TEXT NOT NULL);
        CREATE TABLE measurements (id INTEGER PRIMARY KEY AUTOINCREMENT,
            tank_id INTEGER NOT NULL REFERENCES tanks(id) ON DELETE CASCADE,
            metric TEXT NOT NULL, value REAL NOT NULL, unit TEXT NOT NULL,
            source_type TEXT NOT NULL, source_id TEXT NOT NULL, status TEXT NOT NULL,
            recorded_at TEXT NOT NULL, received_at TEXT NOT NULL, notes TEXT,
            UNIQUE (tank_id, metric, source_id, recorded_at));
        CREATE TABLE care_events (id INTEGER PRIMARY KEY AUTOINCREMENT,
            tank_id INTEGER NOT NULL REFERENCES tanks(id) ON DELETE CASCADE,
            event_type TEXT NOT NULL, amount_percent REAL, notes TEXT,
            occurred_at TEXT NOT NULL, created_at TEXT NOT NULL);
        INSERT INTO tanks VALUES (1, 'Betta Tank', 5, NULL, '2026-12-01T00:00:00+00:00');
        INSERT INTO measurements VALUES (1, 1, 'ph', 7.0, 'pH', 'manual', 'kit', 'ok',
            '2026-12-01T00:00:00+00:00', '2026-12-01T00:00:00+00:00', NULL);
    """)
    old.commit()
    old.close()

    monkeypatch.setenv("AQUARIUM_DB", str(path))
    from fastapi.testclient import TestClient
    from app.main import create_app
    client = TestClient(create_app())   # runs init_db, which migrates

    assert len(client.get("/tanks/1/readings").json()) == 1   # old data kept
    body = fixture("reading_post.json")
    a = client.post("/readings", json=body).json()
    b = client.post("/readings", json=body).json()
    assert a["id"] == b["id"]
    care = fixture("care_post.json")
    assert client.post("/care-events", json=care).json()["id"] == \
           client.post("/care-events", json=care).json()["id"]
    create_app()   # running the migration again is harmless
