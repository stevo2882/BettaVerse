# Aquarium HQ API

Base URL: `http://<host>:8000` (interactive docs at `/docs`).

| Method | Path | Purpose |
|---|---|---|
| GET | `/health` | liveness check |
| POST / GET | `/tanks` | create / list tanks |
| POST | `/readings` | store one reading (sensor, manual, or import) |
| POST | `/readings/batch` | store up to 100 readings atomically |
| GET | `/tanks/{id}/readings` | history (`metric`, `since`, `limit`) |
| GET | `/tanks/{id}/latest` | newest reading per metric |
| GET | `/tanks/{id}/summary` | compact snapshot for the touchscreen (ages in seconds, overall status, last water change) |
| POST | `/care-events` | log water change, feeding, medication, etc. |
| GET | `/tanks/{id}/care-events` | care history |

Every reading carries `source_type` (`sensor` / `manual` / `import`), `source_id`,
a UTC timestamp, a server-assigned unit, and a server-computed `status`
(`ok` / `warning` / `alert`).

## Retries and `client_ref`
`POST /readings` and `POST /care-events` accept an optional `client_ref`
(1-64 chars) chosen by the client for each save. Sending the same `client_ref`
again returns the originally stored row with 201 and stores nothing new:
- readings: unique per tank + `source_id` + `client_ref`
- care events: unique per tank + `client_ref`

This is how the touchscreen retries safely: it has no clock, so it omits
`recorded_at` and sends `client_ref` = `<random boot id>-<counter>`, reused for
every retry of the same save.

Readings that do carry `recorded_at` are also de-duplicated on tank + metric +
`source_id` + `recorded_at`. When `recorded_at` is omitted the server stamps it
with microsecond precision, so two different saves in the same second are both kept.

## Contract fixtures
`docs/contract/` holds example bodies for the three calls the touchscreen makes
(`GET /tanks/{id}/summary`, `POST /readings`, `POST /care-events`). The backend
(`tests/test_contract.py`) and the firmware (`firmware/tests`) both test against them.

Water-quality ranges live in `backend/app/thresholds.py`. The firmware's Log screen
keeps a local copy of them for its live range hint; the backend is the source of truth.

Changing an endpoint? Update the fixtures in `docs/contract/`,
`firmware/aquarium_hq_screen/api_json.cpp` (JSON) and `api.cpp` (HTTP) in the same commit.
