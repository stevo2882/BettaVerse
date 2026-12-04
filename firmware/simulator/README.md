# UI simulator (SDL)

Runs the firmware's real `../aquarium_hq_screen/ui.cpp` in a 320x480 desktop window,
with LVGL in FULL render mode like the panel. The mouse acts as the touchscreen.
Networking is replaced by `sim_api.cpp`, which serves canned data and fakes POSTs.

## Prerequisites (macOS)
```
brew install cmake sdl2 pkg-config
```
LVGL (v9.2.2, matching the firmware) is fetched by CMake on the first configure.

## Build and run
```
cd firmware/simulator
cmake -B build && cmake --build build -j
./build/aquarium_sim
```
Rebuild after every edit to `ui.cpp` (`cmake --build build -j`).

| Variable | Values | Effect |
|---|---|---|
| `AQUARIUM_SCENARIO` | `ok` (default), `warning`, `alert`, `empty`, `noserver`, `nowifi` | Which data/connection state to show |
| `AQUARIUM_SCREEN` | `home` (default), `log` | Screen to open on |
| `AQUARIUM_SCREENSHOT` | `path.bmp` | Render, save the frame as a BMP, and exit |

```
AQUARIUM_SCENARIO=alert ./build/aquarium_sim
AQUARIUM_SCREEN=log AQUARIUM_SCREENSHOT=log.bmp ./build/aquarium_sim
```
Saving on the Log screen "succeeds" after about 0.8 s and updates the Home tile
(status uses a copy of the thresholds in `docs/architecture.md`). In `noserver` and `nowifi` saves
fail with the matching message, like on the device.

## Files
- `lv_conf.h`: simulator-only config (32-bit colour, SDL). Never copy it to the board's
  Arduino `libraries/` folder.
- `stubs/Arduino.h`: just enough of Arduino for `api.h` to compile.
- `sim_api.cpp`: fake `api.h`. Adding a metric means adding it here too.

## Limits
This checks layout, fonts, colours and touch flow. It does not exercise the display
driver, touch controller, PSRAM, Wi-Fi or the real HTTP code; those still need the board.
