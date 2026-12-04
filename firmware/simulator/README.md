# UI simulator (SDL)

Runs the firmware's real `../aquarium_hq_screen/ui.cpp` in a 320x480 desktop window,
with LVGL in FULL render mode like the panel. The mouse acts as the touchscreen.
`sim_api.cpp` runs the firmware's real storage code (`store.cpp`, `metrics.cpp`) on a
folder on the Mac, so saved readings persist between runs like on the board.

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
| `AQUARIUM_SCENARIO` | `ok`, `warning`, `alert`, `empty`, `offline`, `storagefail`, `noclock` | Seed a fresh temporary folder with that state (repeatable screenshots) |
| `AQUARIUM_DATA` | folder (default `build/sim-data`) | Where data persists when no scenario is set |
| `AQUARIUM_SCREEN` | `home` (default), `log` | Screen to open on |
| `AQUARIUM_SCREENSHOT` | `path.bmp` | Render, save the frame as a BMP, and exit |

```
AQUARIUM_SCENARIO=alert ./build/aquarium_sim
AQUARIUM_SCREEN=log AQUARIUM_SCREENSHOT=log.bmp ./build/aquarium_sim
```
Saving on the Log screen writes to the store after about 0.3 s and updates the Home
tile, with status from `metrics.cpp`. In `storagefail` the store can't open, so the
header says "Storage error" and saves fail. Delete `build/sim-data` to start empty.

## Files
- `lv_conf.h`: simulator-only config (32-bit colour, SDL). Never copy it to the board's
  Arduino `libraries/` folder.
- `sim_api.cpp`: `api.h` on the real store, plus the scenario seed data.

## Limits
This checks layout, fonts, colours and touch flow. It does not exercise the display
driver, touch controller, PSRAM, Wi-Fi or the real HTTP code; those still need the board.
