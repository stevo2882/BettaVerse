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
(`ok` / `warning` / `alert`). Re-sending the same tank + metric + source_id +
recorded_at is a no-op, so device retries are safe.

Water-quality ranges live in `backend/app/thresholds.py`. The firmware's Log screen
keeps a local copy of them for its live range hint; the backend is the source of truth.

Changing an endpoint? Update `firmware/aquarium_hq_screen/api.cpp` in the same commit.
