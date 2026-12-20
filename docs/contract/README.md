# JSON (and CSV) format examples

Examples of what Aquarium HQ's phone API sends and accepts (see `docs/api.md`).
`firmware/tests` checks `api_json.cpp` against them, so a code change that would break a
format fails a test.

| File | What it is | Firmware test (`firmware/tests/test_api_json.cpp`) |
|---|---|---|
| `summary_ok.json` | `GET /api/summary` with data | `api_summary_json()` builds the same JSON |
| `summary_empty.json` | `GET /api/summary`, nothing logged | same |
| `readings_recent.json` | `GET /api/readings` | `api_readings_json()` builds the same JSON |
| `trend.json` / `trend_empty.json` | `GET /api/trend` with readings / none | `api_trend_json()` builds the same JSON |
| `care_recent.json` | `GET /api/care-events` | `api_care_json()` builds the same JSON |
| `reading_post.json` | `POST /api/readings` body | `api_parse_reading()` reads it |
| `care_post.json` | `POST /api/care-events` body | `api_parse_care()` reads it |
| `void_post.json` | `POST /api/void` body (undo / remove an entry) | `api_parse_void()` reads it |
| `saved.json` / `error.json` | replies to a POST | `api_saved_json()` / `api_error_json()` |
| `export.csv` | `GET /api/export.csv` | header and rows from `api_csv_row()` match exactly |
| `export.csv` | `POST /api/import` body | `api_csv_import_row()` reads its rows (the two without a time are skipped) |
| `import_result.json` | reply to `POST /api/import` | `api_import_json()` builds the same JSON |
| `update.json` | reply to `POST /api/update` (then the board restarts), with the new image's `firmware_id` | `test_web.cpp`: the reply equals it |
| `settings.json` | `GET /api/settings`, and the reply to `POST /api/settings` | `test_web.cpp`: the replies equal it |
| `login.json` | reply to `POST /api/login` and `POST /api/password` | `test_web.cpp`: the replies have its keys and types |

Changing a format: edit the example, then update `api_json.cpp`, the tests and
`docs/api.md` in the same commit (see CLAUDE.md).
