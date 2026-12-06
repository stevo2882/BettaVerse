# Aquarium HQ touchscreen (Guition JC3248W535, Arduino IDE 2)

**Board just arrived?** Follow [BRINGUP.md](BRINGUP.md).

Home screen (temperature hero + pH / ammonia / nitrite / nitrate tiles) and a Log
screen (manual readings, water changes and other care: feeding, medication, filter, tank clean;
Undo removes a mistaken save). Aquarium HQ runs entirely on this board;
see [docs/architecture.md](../docs/architecture.md) for the design and roadmap.

Readings and water changes are stored on the board's flash (LittleFS) and survive
restarts. Wi-Fi is optional: the header shows **Wi-Fi**, **Setup** or **Offline**, and saving
never needs it. With Wi-Fi the clock is set by NTP and the header shows the local time.
Entries saved before the clock was set are dated once it is; only entries from a boot that
never got the time show "before restart".

**Phones**: on the home network, open `http://aquarium.local` (or the IP under the tiles)
for the summary, logging readings and care events, recent history and a CSV download.
**Joining Wi-Fi**: with no network set (or the saved one failing), the board starts a
hotspot `AquariumHQ`; the screen shows its password. Join it with a phone, the setup page
opens (or go to `http://192.168.4.1`), pick your network and timezone, save.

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
| Partition Scheme | "16M Flash (3MB APP/9.9MB FATFS)" (only sets the size check; the sketch's own `partitions.csv` is what gets flashed) |
| CPU Frequency | 240MHz |

## 4. Configure and run
1. Copy `aquarium_hq_screen/config.example.h` to `aquarium_hq_screen/config.h`. `config.h`
   is gitignored. Setting the Wi-Fi name/password there is optional: the setup hotspot can
   do it instead, and a network saved there wins. Wi-Fi is optional, but without it there's
   no clock and no phone access. (An older `config.h` missing newer settings still builds,
   with defaults.)
2. Open `aquarium_hq_screen.ino`, upload, open Serial Monitor at 115200
   (or `firmware/tools/flash.sh aquarium_hq_screen`). The log shows storage, Wi-Fi, clock,
   web requests and memory every 60 s; BRINGUP.md explains the lines.

## 5. Preview without the board
`simulator/` builds `ui.cpp` into a desktop SDL window on the real storage code, and serves
the phone page at `http://localhost:8080`. See [simulator/README.md](simulator/README.md).

## Known limits / next steps
- Settings shows Wi-Fi (status, IP, signal, phone address or how to join the hotspot), the
  clock and timezone, storage use, uptime and build, and has **Forget Wi-Fi** (tap twice):
  it clears the saved network and turns the setup hotspot on.
- Trends: a chart per metric (7 / 30 / 90 days) over its ok / warning / alert bands, with
  the latest value, low and high. The data task reads the log for it; over 96 readings
  are averaged. The phone page has the same chart (`/api/trend`).
- The panel only supports full-frame updates, so the sketch uses LVGL FULL render mode;
  keep screens static and avoid big animations.
- Thresholds live in `metrics.cpp`; status, validation and the Log screen hint all use them.
- The first boot formats the LittleFS partition (empty history). Flashing a different
  `partitions.csv` layout erases it.
- Host tests: `cd firmware/tests && cmake -B build && cmake --build build -j && ctest --test-dir build`
  checks the store, the JSON against `docs/contract/`, every web route, and (with node) that
  the pages' scripts parse and only look up ids that exist. CI also builds the simulator and
  runs `simulator/smoke.sh`: a screenshot of every scenario (kept as a CI artifact) and a
  phone-server check.
- Saves, Wi-Fi and web requests run in a background task on core 0 (they never stall the
  screen); the serial log shows `[store] reading ph=7: stored` for each save.
- `tools/flash.sh --erase aquarium_hq_screen` wipes the board first: stored readings and the
  saved Wi-Fi network go (BRINGUP.md does this on day one). Download the CSV first; the
  phone page's **Import a CSV** puts it back (entries already there are skipped).
- The serial log times the slow store work: `[trend] ph 30 d: 16 readings, 12 ms`,
  `[web] import 9012 bytes -> 200 in 340 ms: {...}`, and any request over 200 ms.
- Verified: the sketch compiles for the ESP32-S3 with the pinned core, libraries and
  driver (`tools/build.sh`, no warnings in the sketch's files; 50% of the 3MB app partition,
  36% of internal RAM); the UI, storage, routes and pages run in the simulator. **Not yet
  run on the actual board**: BRINGUP.md is the plan, and its step 9 says to update this line.
