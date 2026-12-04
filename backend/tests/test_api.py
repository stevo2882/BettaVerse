def reading(tank_id, **kw):
    base = dict(tank_id=tank_id, metric="temperature_f", value=79.0,
                source_type="sensor", source_id="guition-esp32s3-01",
                recorded_at="2026-12-03T12:00:00Z")
    return {**base, **kw}


def test_health(client):
    assert client.get("/health").json() == {"status": "ok"}


def test_tank_crud_and_duplicate_name(client):
    assert client.post("/tanks", json={"name": "A"}).status_code == 201
    assert client.post("/tanks", json={"name": "A"}).status_code == 409
    assert len(client.get("/tanks").json()) == 1


def test_sensor_and_manual_stored_consistently(client, tank_id):
    s = client.post("/readings", json=reading(tank_id)).json()
    m = client.post("/readings", json=reading(
        tank_id, metric="ph", value=7.0, source_type="manual",
        source_id="api-master-kit")).json()
    assert s["unit"] == "°F" and s["status"] == "ok" and s["source_type"] == "sensor"
    assert m["unit"] == "pH" and m["source_type"] == "manual"
    assert set(s) == set(m)  # identical shape regardless of source


def test_status_levels(client, tank_id):
    def st(v, i):
        return client.post("/readings", json=reading(
            tank_id, value=v, recorded_at=f"2026-12-03T12:0{i}:00Z")).json()["status"]
    assert st(79, 0) == "ok"
    assert st(74, 1) == "warning"
    assert st(90, 2) == "alert"


def test_ammonia_any_detectable_is_not_ok(client, tank_id):
    r = client.post("/readings", json=reading(
        tank_id, metric="ammonia_ppm", value=0.5, source_type="manual",
        source_id="kit")).json()
    assert r["status"] == "alert"


def test_implausible_value_rejected(client, tank_id):
    assert client.post("/readings", json=reading(tank_id, value=500)).status_code == 422
    assert client.post("/readings", json=reading(tank_id, metric="ph", value=15)).status_code == 422


def test_unknown_metric_and_tank(client, tank_id):
    assert client.post("/readings", json=reading(tank_id, metric="salinity")).status_code == 422
    assert client.post("/readings", json=reading(999)).status_code == 404


def test_retry_is_idempotent(client, tank_id):
    a = client.post("/readings", json=reading(tank_id)).json()
    b = client.post("/readings", json=reading(tank_id)).json()
    assert a["id"] == b["id"]
    assert len(client.get(f"/tanks/{tank_id}/readings").json()) == 1


def test_batch(client, tank_id):
    payload = {"readings": [
        reading(tank_id),
        reading(tank_id, metric="ph", value=7.1),
        reading(tank_id),  # duplicate
    ]}
    assert client.post("/readings/batch", json=payload).json() == {"stored": 2, "duplicates": 1}


def test_batch_rolls_back_on_unknown_tank(client, tank_id):
    payload = {"readings": [reading(tank_id), reading(999)]}
    assert client.post("/readings/batch", json=payload).status_code == 404
    assert client.get(f"/tanks/{tank_id}/readings").json() == []


def test_missing_timestamp_is_server_stamped(client, tank_id):
    p = reading(tank_id); del p["recorded_at"]
    assert client.post("/readings", json=p).json()["recorded_at"]


def test_timezone_normalized_to_utc(client, tank_id):
    r = client.post("/readings", json=reading(
        tank_id, recorded_at="2026-12-03T07:00:00-05:00")).json()
    assert r["recorded_at"] == "2026-12-03T12:00:00+00:00"


def test_filters_and_latest(client, tank_id):
    for i, v in enumerate([78, 79, 80]):
        client.post("/readings", json=reading(
            tank_id, value=v, recorded_at=f"2026-12-03T1{i}:00:00Z"))
    client.post("/readings", json=reading(tank_id, metric="ph", value=7.0))
    temps = client.get(f"/tanks/{tank_id}/readings", params={"metric": "temperature_f"}).json()
    assert [t["value"] for t in temps] == [80, 79, 78]  # newest first
    since = client.get(f"/tanks/{tank_id}/readings",
                       params={"since": "2026-12-03T11:00:00Z", "metric": "temperature_f"}).json()
    assert len(since) == 2
    latest = {r["metric"]: r["value"] for r in client.get(f"/tanks/{tank_id}/latest").json()}
    assert latest == {"ph": 7.0, "temperature_f": 80}


def test_care_events(client, tank_id):
    r = client.post("/care-events", json={
        "tank_id": tank_id, "event_type": "water_change", "amount_percent": 30,
        "notes": "dechlorinated", "occurred_at": "2026-12-03T09:00:00Z"})
    assert r.status_code == 201
    assert client.post("/care-events", json={
        "tank_id": tank_id, "event_type": "water_change", "amount_percent": 150}).status_code == 422
    assert client.post("/care-events", json={"tank_id": 999, "event_type": "feeding"}).status_code == 404
    assert len(client.get(f"/tanks/{tank_id}/care-events").json()) == 1


def _ago(seconds):
    from datetime import datetime, timedelta, timezone
    return (datetime.now(timezone.utc) - timedelta(seconds=seconds)).isoformat()


def test_summary_empty_tank(client, tank_id):
    s = client.get(f"/tanks/{tank_id}/summary").json()
    assert s["overall_status"] == "unknown"
    assert s["metrics"] == {} and s["last_water_change_age_seconds"] is None
    assert s["tank_name"] == "Betta Tank"


def test_summary_ages_and_worst_status(client, tank_id):
    client.post("/readings", json=reading(tank_id, value=79, recorded_at=_ago(90)))
    client.post("/readings", json=reading(
        tank_id, metric="nitrate_ppm", value=30, source_type="manual",
        source_id="kit", recorded_at=_ago(7200)))
    client.post("/care-events", json={
        "tank_id": tank_id, "event_type": "water_change", "occurred_at": _ago(172800)})
    s = client.get(f"/tanks/{tank_id}/summary").json()
    assert s["overall_status"] == "warning"
    assert 85 <= s["metrics"]["temperature_f"]["age_seconds"] <= 100
    assert s["metrics"]["nitrate_ppm"]["source_type"] == "manual"
    assert 172790 <= s["last_water_change_age_seconds"] <= 172900


def test_summary_unknown_tank(client):
    assert client.get("/tanks/999/summary").status_code == 404
