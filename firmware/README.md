# Aquarium HQ touchscreen (Guition JC3248W535, Arduino IDE 2)

Home screen (temperature hero + pH / ammonia / nitrite / nitrate tiles) and a Log
screen (manual readings + water changes). Data comes from the backend's
`GET /tanks/{id}/summary`; Save posts to `/readings` and `/care-events`.
Networking runs on core 0 in its own task, so HTTP waits never freeze the UI.

## 1. Arduino IDE 2 setup
**Boards Manager:** install "esp32" by Espressif (a current 3.x release).

**Library Manager:** install
- `lvgl` (9.x)
- `GFX Library for Arduino` by moononournation (latest; 1.5.0+ recommended for this panel)
- `ArduinoJson` (7.x)

**Driver (not in Library Manager):** download the ZIP from
https://github.com/me-processware/JC3248W535-Driver, then
Sketch > Include Library > Add .ZIP Library.

## 2. LVGL config (the usual Arduino gotcha)
LVGL looks for `lv_conf.h` in your Arduino `libraries/` folder, next to the `lvgl/` folder.
1. Copy `libraries/lvgl/lv_conf_template.h` to `libraries/lv_conf.h`
2. Change the first `#if 0` to `#if 1`
3. Confirm `#define LV_COLOR_DEPTH 16`
4. Set these to 1: `LV_FONT_MONTSERRAT_12`, `_16`, `_24`, `_48`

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
1. Copy `aquarium_hq_screen/config.example.h` to `aquarium_hq_screen/config.h` and edit it: Wi-Fi name/password and `API_BASE` (your MacBook's LAN IP). `config.h` is gitignored.
2. On the MacBook, from `backend/`: `uvicorn app.main:app --host 0.0.0.0` (not just localhost), and
   create a tank first: `POST /tanks` -> id 1.
3. Open `aquarium_hq_screen.ino`, upload, open Serial Monitor at 115200.
4. Feed it data from the MacBook before sensors exist:
```
curl -X POST http://localhost:8000/readings -H 'content-type: application/json' \
  -d '{"tank_id":1,"metric":"temperature_f","value":79.2,"source_type":"sensor","source_id":"test"}'
```

## 5. Preview without the board
`simulator/` builds `ui.cpp` into a desktop SDL window with fake data. See
[simulator/README.md](simulator/README.md).

## Known limits / next steps
- Trends and Settings tabs are drawn but not wired yet.
- The panel only supports full-frame updates, so the sketch uses LVGL FULL render mode;
  keep screens static and avoid big animations.
- Log screen's local range check mirrors `app/thresholds.py`; the backend remains the
  source of truth for stored status.
- No auth between device and backend yet; keep it on your home network.
- Verified: ui.cpp, api.cpp and the .ino compile-check against LVGL 9.2.2 and
  ArduinoJson 7.2 headers on a host machine with stubbed ESP32/driver parts.
  Not yet run on the actual board.
