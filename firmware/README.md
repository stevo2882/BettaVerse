# Aquarium HQ touchscreen (Guition JC3248W535, Arduino IDE 2)

**Board just arrived?** Follow [BRINGUP.md](BRINGUP.md).

Home screen (temperature hero + pH / ammonia / nitrite / nitrate tiles) and a Log
screen (manual readings + water changes). Aquarium HQ runs entirely on this board;
see [docs/architecture.md](../docs/architecture.md) for the design and roadmap.

> **Transitional:** the app still fetches its data over HTTP (`api.cpp`) from the old
> server, which has been removed. Until phase 2 adds on-device storage, the app
> boots and shows "No server"; use the simulator to work on screens, and
> `bringup_test` for the hardware.

## 1. Arduino IDE 2 setup
Use the versions `tools/env.sh` pins, which are the ones CI compiles against:

**Boards Manager:** "esp32" by Espressif **3.3.13** (not 4.x yet; untested).

**Library Manager:**
- `lvgl` **9.2.2**
- `GFX Library for Arduino` by moononournation **1.7.0**
- `ArduinoJson` **7.4.3**

**Driver (not in Library Manager):** download the ZIP from
https://github.com/me-processware/JC3248W535-Driver, then
Sketch > Include Library > Add .ZIP Library. CI uses commit `c82abda`.

## 2. LVGL config (the usual Arduino gotcha)
LVGL looks for `lv_conf.h` in your Arduino `libraries/` folder, next to the `lvgl/` folder.
Copy this repo's `lv_conf.board.h` there as `libraries/lv_conf.h`
(on a Mac: `~/Documents/Arduino/libraries/lv_conf.h`). Don't use the simulator's.

## Build from the command line (same as CI)
```
brew install arduino-cli
firmware/tools/build.sh
```
It builds both sketches: the app and `bringup_test` (a hardware check with no LVGL or
Wi-Fi setup; see BRINGUP.md). Versions are pinned in `tools/env.sh`.
`firmware/tools/flash.sh <sketch>` builds, uploads over USB and opens the serial monitor.
The first run installs the pinned core and libraries into `firmware/.arduino/`
(gitignored, about 5 GB; your Arduino IDE setup is untouched), then compiles.
If `config.h` is missing it compiles with `config.example.h`. The ESP32 core also
copies the binaries into `aquarium_hq_screen/build/` (gitignored).
GitHub Actions runs the same script on every change under `firmware/`.

## 3. Tools menu (Board: "ESP32S3 Dev Module")
| Setting | Value |
|---|---|
| USB CDC On Boot | Enabled |
| Flash Size | 16MB |
| PSRAM | **OPI PSRAM** (required; the display buffer lives in PSRAM) |
| Flash Mode / Frequency | DIO / 80MHz (the driver README's setting; try QIO if you like) |
| Partition Scheme | any 16MB scheme with an app partition of 3MB or more |
| CPU Frequency | 240MHz |

## 4. Configure and run
1. Copy `aquarium_hq_screen/config.example.h` to `aquarium_hq_screen/config.h` and set your
   Wi-Fi name/password (2.4 GHz). `config.h` is gitignored. (`API_BASE` goes away in phase 2.)
2. Open `aquarium_hq_screen.ino`, upload, open Serial Monitor at 115200
   (or `firmware/tools/flash.sh aquarium_hq_screen`). The log shows Wi-Fi, HTTP results
   and memory every 60 s; BRINGUP.md explains the lines.

## 5. Preview without the board
`simulator/` builds `ui.cpp` into a desktop SDL window with fake data. See
[simulator/README.md](simulator/README.md).

## Known limits / next steps
- Trends and Settings tabs are drawn but not wired yet.
- The panel only supports full-frame updates, so the sketch uses LVGL FULL render mode;
  keep screens static and avoid big animations.
- The Log screen's range hint (`LOGM` in `ui.cpp`) copies the thresholds in
  docs/architecture.md; phase 2 gives the firmware one shared copy.
- Host tests: `cd firmware/tests && cmake -B build && cmake --build build -j && ctest --test-dir build`
  checks the JSON parsing/building in `api_json.cpp` against `docs/contract/` (CI runs it).
- Saves are retried up to 3 times on timeouts/5xx with the same `client_ref`. Without
  Wi-Fi, saves fail at once ("no Wi-Fi"). (Transitional: saves become local in phase 2.)
- Verified: the sketch compiles for the ESP32-S3 with the pinned core, libraries and
  driver (`tools/build.sh`, no warnings in the sketch's files; 47% of the 3MB app partition,
  35% of internal RAM). Not yet run on the actual board.
