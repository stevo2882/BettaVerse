import sqlite3
from datetime import datetime, timezone

from fastapi import Depends, FastAPI, HTTPException, Query

from .db import get_conn, init_db
from .schemas import (
    BatchIn, BatchOut, CareEventIn, CareEventOut, ReadingIn, ReadingOut,
    TankIn, TankOut, utc_iso,
)
from .thresholds import SPECS, Metric, evaluate

Conn = sqlite3.Connection


def _require_tank(conn: Conn, tank_id: int) -> None:
    if not conn.execute("SELECT 1 FROM tanks WHERE id=?", (tank_id,)).fetchone():
        raise HTTPException(404, f"tank {tank_id} not found")


def _insert_reading(conn: Conn, r: ReadingIn) -> tuple[int, bool]:
    """Returns (row id, created). Re-sending the same reading is a no-op: same
    client_ref (per tank + source_id), or same metric + source_id + recorded_at."""
    _require_tank(conn, r.tank_id)
    # Server-stamped readings get microseconds so two different saves in the same
    # second don't collide on the timestamp key (retries are caught by client_ref).
    # Strings still sort in time order: "...:05+00:00" < "...:05.1234+00:00".
    recorded = utc_iso(r.recorded_at) if r.recorded_at else utc_iso(timespec="microseconds")
    cur = conn.execute(
        """INSERT INTO measurements
           (tank_id, metric, value, unit, source_type, source_id, status,
            recorded_at, received_at, notes, client_ref)
           VALUES (?,?,?,?,?,?,?,?,?,?,?)
           ON CONFLICT DO NOTHING""",
        (r.tank_id, r.metric.value, r.value, SPECS[r.metric].unit,
         r.source_type.value, r.source_id, evaluate(r.metric, r.value).value,
         recorded, utc_iso(), r.notes, r.client_ref),
    )
    if cur.rowcount:
        return cur.lastrowid, True
    row = None
    if r.client_ref is not None:
        row = conn.execute(
            "SELECT id FROM measurements WHERE tank_id=? AND source_id=? AND client_ref=?",
            (r.tank_id, r.source_id, r.client_ref),
        ).fetchone()
    if row is None:
        row = conn.execute(
            "SELECT id FROM measurements WHERE tank_id=? AND metric=? AND source_id=? AND recorded_at=?",
            (r.tank_id, r.metric.value, r.source_id, recorded),
        ).fetchone()
    return row["id"], False


def _reading(conn: Conn, rid: int) -> dict:
    return dict(conn.execute("SELECT * FROM measurements WHERE id=?", (rid,)).fetchone())


_RANK = {"ok": 0, "warning": 1, "alert": 2}


def _latest_by_metric(conn: Conn, tank_id: int) -> dict[str, dict]:
    rows = conn.execute(
        "SELECT * FROM measurements WHERE tank_id=? ORDER BY recorded_at DESC, id DESC",
        (tank_id,),
    )
    seen: dict[str, dict] = {}
    for r in rows:
        seen.setdefault(r["metric"], dict(r))
    return seen


def create_app() -> FastAPI:
    init_db()
    app = FastAPI(title="Aquarium HQ", version="0.1.0")

    @app.get("/health")
    def health():
        return {"status": "ok"}

    # ---- tanks ----
    @app.post("/tanks", response_model=TankOut, status_code=201)
    def create_tank(body: TankIn, conn: Conn = Depends(get_conn)):
        try:
            cur = conn.execute(
                "INSERT INTO tanks (name, volume_gallons, notes, created_at) VALUES (?,?,?,?)",
                (body.name, body.volume_gallons, body.notes, utc_iso()),
            )
        except sqlite3.IntegrityError:
            raise HTTPException(409, "a tank with that name already exists")
        conn.commit()
        return dict(conn.execute("SELECT * FROM tanks WHERE id=?", (cur.lastrowid,)).fetchone())

    @app.get("/tanks", response_model=list[TankOut])
    def list_tanks(conn: Conn = Depends(get_conn)):
        return [dict(r) for r in conn.execute("SELECT * FROM tanks ORDER BY id")]

    # ---- readings ----
    @app.post("/readings", response_model=ReadingOut, status_code=201)
    def add_reading(body: ReadingIn, conn: Conn = Depends(get_conn)):
        rid, _ = _insert_reading(conn, body)
        conn.commit()
        return _reading(conn, rid)

    @app.post("/readings/batch", response_model=BatchOut, status_code=201)
    def add_batch(body: BatchIn, conn: Conn = Depends(get_conn)):
        stored = dupes = 0
        try:
            for r in body.readings:
                _, created = _insert_reading(conn, r)
                stored += created
                dupes += not created
        except HTTPException:
            conn.rollback()
            raise
        conn.commit()
        return {"stored": stored, "duplicates": dupes}

    @app.get("/tanks/{tank_id}/readings", response_model=list[ReadingOut])
    def list_readings(
        tank_id: int,
        metric: Metric | None = None,
        since: datetime | None = None,
        limit: int = Query(200, ge=1, le=5000),
        conn: Conn = Depends(get_conn),
    ):
        _require_tank(conn, tank_id)
        sql, args = "SELECT * FROM measurements WHERE tank_id=?", [tank_id]
        if metric:
            sql += " AND metric=?"; args.append(metric.value)
        if since:
            sql += " AND recorded_at>=?"; args.append(utc_iso(since))
        sql += " ORDER BY recorded_at DESC, id DESC LIMIT ?"; args.append(limit)
        return [dict(r) for r in conn.execute(sql, args)]

    @app.get("/tanks/{tank_id}/latest", response_model=list[ReadingOut])
    def latest(tank_id: int, conn: Conn = Depends(get_conn)):
        """Most recent reading per metric, whatever its source (what a dashboard shows)."""
        _require_tank(conn, tank_id)
        seen = _latest_by_metric(conn, tank_id)
        return sorted(seen.values(), key=lambda r: r["metric"])


    @app.get("/tanks/{tank_id}/summary")
    def summary(tank_id: int, conn: Conn = Depends(get_conn)):
        """Compact snapshot for small devices: ages are computed here, so the
        ESP32 needs no clock or date parsing."""
        tank = conn.execute("SELECT name FROM tanks WHERE id=?", (tank_id,)).fetchone()
        if not tank:
            raise HTTPException(404, f"tank {tank_id} not found")
        now = datetime.now(timezone.utc)

        def age(iso: str) -> int:
            return max(0, int((now - datetime.fromisoformat(iso)).total_seconds()))

        metrics = {
            k: {"value": r["value"], "unit": r["unit"], "status": r["status"],
                "source_type": r["source_type"], "age_seconds": age(r["recorded_at"])}
            for k, r in _latest_by_metric(conn, tank_id).items()
        }
        overall = max((m["status"] for m in metrics.values()),
                      key=_RANK.get, default="unknown")
        wc = conn.execute(
            "SELECT occurred_at FROM care_events WHERE tank_id=? AND event_type='water_change' "
            "ORDER BY occurred_at DESC LIMIT 1", (tank_id,)).fetchone()
        return {
            "tank_id": tank_id, "tank_name": tank["name"], "overall_status": overall,
            "metrics": metrics,
            "last_water_change_age_seconds": age(wc["occurred_at"]) if wc else None,
        }

    # ---- care events ----
    @app.post("/care-events", response_model=CareEventOut, status_code=201)
    def add_care_event(body: CareEventIn, conn: Conn = Depends(get_conn)):
        _require_tank(conn, body.tank_id)
        cur = conn.execute(
            """INSERT INTO care_events
               (tank_id, event_type, amount_percent, notes, occurred_at, created_at, client_ref)
               VALUES (?,?,?,?,?,?,?)
               ON CONFLICT DO NOTHING""",
            (body.tank_id, body.event_type.value, body.amount_percent, body.notes,
             utc_iso(body.occurred_at), utc_iso(), body.client_ref),
        )
        conn.commit()
        if cur.rowcount:
            eid = cur.lastrowid
        else:  # same client_ref already stored: a retry, return the original
            eid = conn.execute("SELECT id FROM care_events WHERE tank_id=? AND client_ref=?",
                               (body.tank_id, body.client_ref)).fetchone()["id"]
        return dict(conn.execute("SELECT * FROM care_events WHERE id=?", (eid,)).fetchone())

    @app.get("/tanks/{tank_id}/care-events", response_model=list[CareEventOut])
    def list_care_events(tank_id: int, limit: int = Query(100, ge=1, le=1000),
                         conn: Conn = Depends(get_conn)):
        _require_tank(conn, tank_id)
        return [dict(r) for r in conn.execute(
            "SELECT * FROM care_events WHERE tank_id=? ORDER BY occurred_at DESC, id DESC LIMIT ?",
            (tank_id, limit))]

    return app


app = create_app()
