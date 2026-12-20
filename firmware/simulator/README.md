# UI simulator (SDL)

Runs the firmware's real `../aquarium_hq_screen/ui.cpp` in a 320x480 desktop window,
with LVGL in FULL render mode like the panel. The mouse acts as the touchscreen.
`sim_api.cpp` runs the firmware's real storage code (`store.cpp`, `metrics.cpp`) on a
folder on your computer, so saved readings persist between runs like on the board. It also
serves the phone page and JSON API (the firmware's real `web_api.cpp`) at
`http://localhost:8080`, so you can try the phone side in a browser.

## Prerequisites (macOS)
```
brew install cmake sdl2 pkg-config
```
LVGL (v9.2.2) and ArduinoJson (7.4.3), matching the firmware, are fetched by CMake on the
first configure.

## Build and run
```
cd firmware/simulator
cmake -B build && cmake --build build -j
./build/aquarium_sim
```
Rebuild after every edit to `ui.cpp` (`cmake --build build -j`).

| Variable | Values | Effect |
|---|---|---|
| `AQUARIUM_SCENARIO` | `ok`, `warning`, `alert`, `empty`, `offline`, `storagefail`, `noclock`, `setup`, `probe`, `probemissing`, `updating`, `card`, `cardmissing` | Seed a fresh temporary folder with that state (repeatable screenshots). `setup`: no home network, hotspot on. `probe`: `ok` plus a live temperature probe; `probemissing`: one that stopped answering; `updating`: a firmware update arriving (the screen's overlay); `card`: the log on a microSD card; `cardmissing`: the card the log moved to isn't in |
| `AQUARIUM_PROBE` | `1` | A fake temperature probe (~78.6 °F), stored like the board's; works with saved data too |
| `AQUARIUM_CARD` | folder | A microSD card in the slot (the board's `/sdcard/aquarium-hq`), without a scenario: the real `card.cpp` runs at start. The first time the data folder's log is copied onto it; start without it and the card is missing (saving to the data folder); start with it again and what was saved meanwhile goes onto it |
| `AQUARIUM_TREND_DELAY_MS` | `200` | Answer Trends requests that long after they're made, as the board's data task does with a long log, instead of at once (the `trends_after_save` golden) |
| `AQUARIUM_UPDATE_ROLLBACK` | `1` | After a firmware update (`POST /api/update`) the simulator acts out the restart; it comes back running the sent image (`/api/status` `firmware_id`; the `firmware` label stays the same, like a board build whose stamp didn't change); with this it comes back with the old image id, as after a rollback |
| `AQUARIUM_PASSWORD` | 8-64 characters | Sets the device password at start (kept in the data folder): saves from phones then need a login |
| `AQUARIUM_HTTP_PORT` | port (default `8080`, `0` = off) | Phone page / API server (off when taking a screenshot) |
| `AQUARIUM_DATA` | folder (default `build/sim-data`) | Where data persists when no scenario is set |
| `AQUARIUM_SCREEN` | `home` (default), `trends`, `log`, `settings` | Screen to open on |
| `AQUARIUM_SCREENSHOT` | `path.png` or `path.bmp` | Render, save the frame (PNG, or BMP by extension), and exit |
| `AQUARIUM_GOLDEN` | `golden.png` | Then compare the frame with it, pixel for pixel: exit 3 if any pixel differs (writes `path-diff.png`, changed pixels red), 4 if it is missing |
| `AQUARIUM_TAPS` | `Fed;wait;Undo` | Steps first, 300 ms apart (the screenshot waits for them): a button's text (icon left out), `x,y` (a point), `wait`, or `remove:<metric>` (removes all of a metric's readings, as the phone's Remove would, e.g. `remove:temperature_f`; the phone server is off in screenshot runs). A text that matches no visible, enabled button, or more than one, or a `remove:` with nothing to remove, exits with code 2 |
| `AQUARIUM_NOW` | epoch seconds | Fixed clock (time still moves with uptime) and boot id `1`; Settings shows `Built simulator` |
| `AQUARIUM_BOOT_ID` | number | Fixed boot id |

```
AQUARIUM_SCENARIO=alert ./build/aquarium_sim
AQUARIUM_SCREEN=log AQUARIUM_SCREENSHOT=log.png ./build/aquarium_sim
AQUARIUM_SCREEN=settings AQUARIUM_TAPS="Forget Wi-Fi and start setup" AQUARIUM_SCREENSHOT=armed.png ./build/aquarium_sim
AQUARIUM_NOW=1767283200 AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="Fed;wait;wait;Undo" AQUARIUM_SCREENSHOT=undone.png AQUARIUM_GOLDEN=goldens/log_undone.png ./build/aquarium_sim
```
Repeatable screenshots: a screenshot run uses virtual time (each loop step is exactly 5 ms of
LVGL time, with no waiting), so taps, the 0.3 s save and the capture land on the same frame on
any machine, and it finishes in well under a second. With a scenario and `AQUARIUM_NOW`, the
same settings give the same image byte for byte, on macOS and Linux alike. Local times are shown in the device timezone
(`TZ` is set from it, as on the board), not the computer's.

The `ok`, `warning` and `alert` scenarios include 90 days of history for Trends (a
reading every 2 days, temperature every 3 h, drifting to the scenario's values).

Settings: **Forget Wi-Fi** (two taps) clears the fake saved network and turns the setup
hotspot on, as the board does.

Smoke test (what CI runs, under `xvfb-run`): `./smoke.sh [out_dir]` screenshots every
scenario plus Trends, Log, Settings and the armed Forget button into `build/smoke` (fixed clock)
and compares each with its golden image in `goldens/`, pixel for pixel. A changed frame fails and
leaves `NAME-diff.png` beside `NAME.png` (CI uploads them as the `simulator-screenshots`
artifact). After an intended UI change, `UPDATE_GOLDENS=1 ./smoke.sh` renders each frame twice,
refuses one that doesn't repeat, rewrites `goldens/`, and removes goldens no shot renders; look
at the changed PNGs and commit them with the change. Then it checks
that the phone server serves the page. The API, the phone and setup pages (WebKit and Chromium)
and phone-to-screen journeys are tested with Playwright in `firmware/e2e` (see its README;
each test starts its own simulator).
Saving on the Log screen writes to the store after about 0.3 s and updates the Home
tile, with status from `metrics.cpp`. In `storagefail` the store can't open, so the
header says "Storage error" and saves fail. Delete `build/sim-data` to start empty.

Phone side: open `http://localhost:8080` (Chrome's device toolbar for a phone-sized view).
Saves from the page show up on the screen within a second, and the other way round. In
`setup`, `/` is the setup page; Wi-Fi is faked: the scan lists made-up networks and any
network "connects". Try the API from a terminal:
```
curl localhost:8080/api/summary
curl -X POST localhost:8080/api/readings -d '{"metric":"ph","value":7.2,"client_ref":"t1"}'
curl -o export.csv localhost:8080/api/export.csv
```

## Files
- `lv_conf.h`: simulator-only config (32-bit colour, SDL). Never copy it to the board's
  Arduino `libraries/` folder.
- `sim_api.cpp`: `api.h` on the real store, the scenario seed data and fake Wi-Fi state.
- `sim_http.cpp`: a minimal single-threaded HTTP server (localhost only) for `web_api.cpp`.

## Limits
This checks layout, fonts, colours and touch flow. It does not exercise the display
driver, touch controller, PSRAM, Wi-Fi, the hotspot, mDNS or the Arduino `WebServer`;
those still need the board. The routes and pages are the same code the board serves.
