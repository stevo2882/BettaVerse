# Aquarium HQ

Betta tank monitoring: a FastAPI + SQLite backend (`backend/`) and an ESP32-S3
touchscreen firmware (`firmware/`, Guition JC3248W535, Arduino IDE 2, LVGL 9).
The backend is source-agnostic: sensor, manual test, or import all go into one
`measurements` table with `source_type`, `source_id`, UTC timestamp, unit, and status.

## Commands
- Backend tests: `cd backend && pytest` (pytest.ini sets the import path)
- Run server: `cd backend && uvicorn app.main:app --reload --host 0.0.0.0`
- DB file: `aquarium.db` (override with `AQUARIUM_DB`). Never commit it.
- UI simulator (runs the firmware's real `ui.cpp` in an SDL window):
  `cd firmware/simulator && cmake -B build && cmake --build build -j && ./build/aquarium_sim`
  Try states with `AQUARIUM_SCENARIO=ok|warning|alert|empty|noserver|nowifi`.
- Firmware host tests (JSON contract code, no board needed):
  `cd firmware/tests && cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure`
- ESP32 compile (pinned toolchain in `firmware/.arduino`, same as CI): `firmware/tools/build.sh [sketch]`
- Flash + serial monitor (needs the board): `firmware/tools/flash.sh <sketch> [port]`
- Always run `pytest` before committing backend changes, rebuild the simulator after editing
  `firmware/aquarium_hq_screen/ui.cpp`, and run the host tests after editing `api_json.cpp`.

## Layout
- `backend/app/` : `main.py` (routes), `schemas.py` (Pydantic), `db.py` (SQLite),
  `thresholds.py` (metrics, units, plausible limits, ok/warning/alert ranges)
- `firmware/aquarium_hq_screen/` : `.ino` (display, touch, LVGL setup), `ui.cpp` (screens),
  `api.cpp/.h` (Wi-Fi + HTTP in a background task), `api_json.cpp/.h` (JSON parse/build,
  no network, host-testable), `config.example.h`
- `firmware/bringup_test/` : standalone panel/touch/Wi-Fi hardware check (no LVGL)
- `firmware/tests/` : desktop tests for `api_json.cpp` against `docs/contract/`
- `firmware/tools/` : `env.sh` (pinned versions, FQBN), `build.sh`, `flash.sh`
- `firmware/lv_conf.board.h` : the board's LVGL config; `firmware/BRINGUP.md` : day-one checklist
- `firmware/simulator/` : desktop harness, own `lv_conf.h`, fake data in `sim_api.cpp`
- `docs/api.md` : endpoint reference; `docs/contract/` : example JSON both sides test against

## The API contract (keep both sides in sync in the same commit)
The firmware calls `GET /tanks/{id}/summary`, `POST /readings`, `POST /care-events`.
- Changing an endpoint or JSON field means updating `backend/` and its tests, the fixtures in
  `docs/contract/`, `firmware/aquarium_hq_screen/api_json.cpp` (JSON) and `api.cpp` (HTTP, if
  the path or retry rules change), `firmware/tests/`, and `docs/api.md` together.
- Adding a metric touches: `thresholds.py` (`Metric`, `SPECS`), backend tests,
  firmware `api.h` (`MetricId`), `api_json.cpp` (`METRIC_KEYS`), `ui.cpp` (`TILE_NAMES`,
  `LOGM`, value formatting in `apply_metric`), `simulator/sim_api.cpp` (`METRIC_KEYS`,
  `RANGES`), and `docs/contract/summary_ok.json` plus the host test that reads it.
- Thresholds live in `thresholds.py`. `LOGM` in `ui.cpp` mirrors them for the Log
  screen's live hint only; the backend's computed `status` is the source of truth.
- The device has no clock: the server sends `age_seconds`; never add date parsing to firmware.

## Backend conventions
- stdlib `sqlite3`, parameterized SQL only, foreign keys on. Timestamps are stored as UTC ISO-8601 strings.
- Device retries must stay safe. The device has no clock, so it sends `client_ref` (unique per
  save, reused on retry): readings dedupe on (tank_id, source_id, client_ref), care events on
  (tank_id, client_ref). Timestamped readings also dedupe on (tank_id, metric, source_id, recorded_at);
  server-stamped `recorded_at` has microseconds so distinct same-second saves don't merge.
- Schema changes to existing tables go in `db.py` `ADDED_COLUMNS`/`INDEXES` so old databases upgrade.
- Units are assigned by the server from the metric, never trusted from the client.
- Every endpoint gets tests (`backend/tests/test_api.py`, contract checks in `test_contract.py`);
  use the `client`/`tank_id` fixtures.
- No authentication yet. Do not expose the server beyond the home network.

## Firmware constraints (do not break these)
- Panel is 320x480 portrait, native orientation. It has no hardware rotation and only supports
  full-frame updates, so LVGL runs in FULL render mode. Keep screens mostly static; avoid large animations.
- Arduino requires the sketch folder name to match the `.ino` name (`aquarium_hq_screen`).
- Board settings: ESP32S3 Dev Module, PSRAM = OPI PSRAM, 16MB flash. The draw buffer lives in PSRAM.
- HTTP and Wi-Fi run only in the network task on core 0. Never call LVGL from that task;
  the UI reads data through `api_get_snapshot()` (mutex-protected copy) and posts via the queue.
- Built-in Montserrat fonts here: 12, 14 (default), 16, 24, 48. Stick to ASCII plus the degree sign
  and `LV_SYMBOL_*` icons. Characters like the middle dot or em dash are missing from the font.
- The board's LVGL config is `firmware/lv_conf.board.h` (`build.sh` copies it to `libraries/lv_conf.h`;
  IDE users copy it to their Arduino `libraries/` folder). The simulator has its own
  `simulator/lv_conf.h` (32-bit colour, SDL on). Don't mix them. Keep their font lists in sync.
- `firmware/aquarium_hq_screen/config.h` holds Wi-Fi credentials and is gitignored. Only edit
  `config.example.h`. Never commit secrets.

## Verification limits
Claude Code can run the backend tests, the firmware host tests, compile both sketches for the ESP32
(`firmware/tools/build.sh`, needs `brew install arduino-cli`), and build/launch the simulator.
It cannot flash or run the board unless one is plugged in. Never claim firmware was tested on
hardware; say what was verified (pytest, host tests, ESP32 compile, simulator) and what still
needs a real-board check (BRINGUP.md).

## Git
Small, focused commits. Use a branch and open a PR for each feature. Describe what was verified.