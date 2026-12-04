# API contract fixtures

Example JSON for the three calls the touchscreen makes. Both sides test against these
files, so a change that breaks the firmware/backend contract fails a test on whichever
side drifted.

| File | Backend test (`backend/tests/test_contract.py`) | Firmware test (`firmware/tests/`) |
|---|---|---|
| `summary_ok.json` | a real `GET /tanks/{id}/summary` has the same keys and JSON types | parses into the expected `Snapshot` |
| `summary_empty.json` | same, for a tank with no data | parses to "no data" tiles |
| `reading_post.json` | `POST /readings` accepts it; sending it twice stores one row | `api_build_reading()` produces the same JSON |
| `care_post.json` | `POST /care-events` accepts it; sending it twice stores one row | `api_build_care()` produces the same JSON |

Changing the contract: edit the fixture, then update the backend, `api_json.cpp`,
`docs/api.md` and both test suites in the same commit (see CLAUDE.md).
