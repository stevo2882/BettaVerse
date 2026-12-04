# Aquarium HQ

Betta tank monitoring that runs entirely on one ESP32-S3 touchscreen (Guition JC3248W535,
Arduino framework, LVGL 9). **The Guition is the computer:** no server, Pi or always-on PC.
It stores its own data (LittleFS, microSD later) and serves phones over Wi-Fi (HTTP + JSON).
Design and phased roadmap: `docs/architecture.md`. Every reading keeps `source_type`
(sensor / manual / import), `source_id`, a timestamp, unit and status.

Python is allowed only for optional Mac-side tools (analysis, scripts), never as something
Aquarium HQ needs to run. Don't reintroduce a backend server.

## Commands
- UI simulator (runs the firmware's real `ui.cpp` in an SDL window):
  `cd firmware/simulator && cmake -B build && cmake --build build -j && ./build/aquarium_sim`
  Try states with `AQUARIUM_SCENARIO=ok|warning|alert|empty|noserver|nowifi`.
- Firmware host tests (portable code, no board needed):
  `cd firmware/tests && cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure`
- ESP32 compile (pinned toolchain in `firmware/.arduino`, same as CI): `firmware/tools/build.sh [sketch]`
- Flash + serial monitor (needs the board): `firmware/tools/flash.sh <sketch> [port]`
- Rebuild the simulator after editing `ui.cpp`, run the host tests after editing portable code
  (`api_json.cpp`, and the data core from phase 2), and run `build.sh` before committing firmware.

## Layout
- `firmware/aquarium_hq_screen/` : `.ino` (display, touch, LVGL setup), `ui.cpp` (screens),
  `api.cpp/.h` (data access for the UI; transitional HTTP client until phase 2),
  `api_json.cpp/.h` (JSON parse/build, no network, host-testable), `config.example.h`
- `firmware/bringup_test/` : standalone panel/touch/Wi-Fi hardware check (no LVGL)
- `firmware/tests/` : desktop tests for portable code, against `docs/contract/`
- `firmware/tools/` : `env.sh` (pinned versions, FQBN), `build.sh`, `flash.sh`
- `firmware/lv_conf.board.h` : the board's LVGL config; `firmware/BRINGUP.md` : day-one checklist
- `firmware/simulator/` : desktop harness, own `lv_conf.h`, fake data in `sim_api.cpp`
- `docs/architecture.md` : design, thresholds table, roadmap; `docs/api.md` : the device's
  planned JSON API; `docs/contract/` : example JSON the host tests check

## Data rules
- Thresholds (units, plausible limits, ok/warning/alert ranges) are in the table in
  `docs/architecture.md` until phase 2 moves them into one firmware header. Until then
  `LOGM` in `ui.cpp` and `RANGES` in `simulator/sim_api.cpp` are copies; keep all three in sync.
- The device assigns units and computes status itself; never trust them from a client
  (phone page or script). Reject values outside the plausible range.
- Saves must be safe to retry: POSTs from phones carry `client_ref`; a repeat stores nothing.
- Changing a JSON format means updating `docs/contract/`, `api_json.cpp`, `firmware/tests/` and
  `docs/api.md` in the same commit.
- Adding a metric touches: the thresholds (see above), `api.h` (`MetricId`), `api_json.cpp`
  (`METRIC_KEYS`), `ui.cpp` (`TILE_NAMES`, `LOGM`, value formatting in `apply_metric`),
  `simulator/sim_api.cpp` (`METRIC_KEYS`, `RANGES`), `docs/contract/summary_ok.json` and its test.
- Storage goes through an interface (LittleFS now, microSD later); keep file formats
  versioned so existing data on a board survives firmware updates.
- Clients get ages in seconds (`age_seconds`), so the phone page needs no date maths.
- No authentication yet. Keep Aquarium HQ on the home network; never expose it to the internet.

## Firmware constraints (do not break these)
- Panel is 320x480 portrait, native orientation. It has no hardware rotation and only supports
  full-frame updates, so LVGL runs in FULL render mode. Keep screens mostly static; avoid large animations.
- Arduino requires the sketch folder name to match the `.ino` name (`aquarium_hq_screen`).
- Board settings: ESP32S3 Dev Module, PSRAM = OPI PSRAM, 16MB flash. The draw buffer lives in PSRAM.
- Wi-Fi, HTTP (client or server) and other blocking network work run in tasks on core 0. Never call
  LVGL from them; the UI reads data through `api_get_snapshot()` (mutex-protected copy) and sends
  writes through the queue. Shared data (the store) is mutex-protected.
- Built-in Montserrat fonts here: 12, 14 (default), 16, 24, 48. Stick to ASCII plus the degree sign
  and `LV_SYMBOL_*` icons. Characters like the middle dot or em dash are missing from the font.
- The board's LVGL config is `firmware/lv_conf.board.h` (`build.sh` copies it to `libraries/lv_conf.h`;
  IDE users copy it to their Arduino `libraries/` folder). The simulator has its own
  `simulator/lv_conf.h` (32-bit colour, SDL on). Don't mix them. Keep their font lists in sync.
- Keep code portable where it can be (no Arduino/LVGL/Wi-Fi in the data core) so it runs in
  host tests and the simulator; keep Arduino-specific parts thin.
- `firmware/aquarium_hq_screen/config.h` holds Wi-Fi credentials and is gitignored. Only edit
  `config.example.h`. Never commit secrets.

## Verification limits
Claude Code can run the firmware host tests, compile both sketches for the ESP32
(`firmware/tools/build.sh`, needs `brew install arduino-cli`), and build/launch the simulator.
It cannot flash or run the board unless one is plugged in. Never claim firmware was tested on
hardware; say what was verified (host tests, ESP32 compile, simulator) and what still needs a
real-board check (BRINGUP.md).

## Git
Small, focused commits. Use a branch and open a PR for each feature. Describe what was verified.
