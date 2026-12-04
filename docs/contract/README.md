# JSON format examples

Example JSON for Aquarium HQ's summary and its two kinds of save. They pin down the
formats the device's own API will use (phone page, scripts; see `docs/api.md`).
`firmware/tests` checks `api_json.cpp` against them, so a change to the code that would
break the format fails a test.

| File | Firmware test (`firmware/tests/test_api_json.cpp`) |
|---|---|
| `summary_ok.json` | parses into the expected `Snapshot` (extra metrics such as `tds_ppm` ignored) |
| `summary_empty.json` | parses to "no data" tiles |
| `reading_post.json` | `api_build_reading()` produces the same JSON |
| `care_post.json` | `api_build_care()` produces the same JSON |

Changing a format: edit the example, then update `api_json.cpp`, the tests and
`docs/api.md` in the same commit (see CLAUDE.md).
