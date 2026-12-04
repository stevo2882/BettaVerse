# Aquarium HQ (backend)

FastAPI + SQLite + Pydantic. Source-agnostic: sensor, manual test, or import
all land in the same `measurements` table with `source_type`, `source_id`,
timestamp, and computed `status`.

## Run
    cd backend
    python3 -m venv .venv && source .venv/bin/activate
    pip install -r requirements.txt
    pytest   # or: python -m pytest
    uvicorn app.main:app --reload --host 0.0.0.0   # docs at /docs
DB file: `aquarium.db` (override with `AQUARIUM_DB=/path/to.db`).

## Endpoints
- `POST /tanks`, `GET /tanks`
- `POST /readings`, `POST /readings/batch` (idempotent on tank+metric+source_id+recorded_at)
- `GET /tanks/{id}/readings?metric=&since=&limit=`, `GET /tanks/{id}/latest`
- `GET /tanks/{id}/summary` (compact snapshot for the touchscreen: latest per metric with `age_seconds`, overall status, last water change)
- `POST /care-events`, `GET /tanks/{id}/care-events`

## ESP32-S3 later
POST JSON to `/readings` with `source_type: "sensor"` and a stable `source_id`.
`recorded_at` may be omitted (server stamps it); retries are safe if you send it.
Tune ranges in `app/thresholds.py`.

## Example
    curl -X POST localhost:8000/tanks -H 'content-type: application/json' -d '{"name":"Betta Tank","volume_gallons":5}'
    curl -X POST localhost:8000/readings -H 'content-type: application/json' \
      -d '{"tank_id":1,"metric":"temperature_f","value":79.2,"source_type":"sensor","source_id":"guition-esp32s3-01"}'
