# Architecture (standalone)

Aquarium HQ v1 runs entirely on the Guition JC3248W535 (ESP32-S3, 16 MB flash,
8 MB PSRAM, 320x480 touch panel). There is no server. Camera processing or heavier
analytics, if ever wanted, would be a separate project.

## Pieces
| Piece | Where | Notes |
|---|---|---|
| Touchscreen UI | `ui.cpp`, LVGL 9, core 1 | Home + Log screens today; Trends/Settings later |
| Data core | portable C++ (phase 2) | thresholds, readings/care-event log, summary. No Arduino, LVGL or Wi-Fi, so it is unit-tested on the Mac and used by the simulator |
| Storage | LittleFS on flash (phase 2) | behind a small interface so a microSD backend can be added later |
| Clock | NTP over home Wi-Fi (phase 3) | timezone setting; readings saved before the first sync are corrected afterwards |
| Wi-Fi | home network + "AquariumHQ" setup hotspot (phase 4) | credentials saved on the device (NVS); `config.h` only gives defaults |
| Phone access | HTTP server on core 0 (phase 4) | `http://aquarium.local`: a small HTML/JS page, a JSON API (formats in `docs/contract/`), CSV export |

Threading rule (unchanged): Wi-Fi and HTTP run on core 0 and never call LVGL. The UI
reads data through a mutex-protected snapshot and sends writes through a queue.

## Flash layout (phase 2)
A `partitions.csv` in the sketch folder: two 3 MB app slots (room for updates over
Wi-Fi later) and about 9.9 MB of LittleFS. Temperature every 15 min (~35,000 entries a
year) plus manual tests is roughly 1 MB a year, so years of history fit.

## Thresholds
These were the backend's `thresholds.py` values. Phase 2 makes the firmware the single
source of truth; until then `ui.cpp` (`LOGM`) and `simulator/sim_api.cpp` (`RANGES`)
carry copies.

| Metric | Unit | Plausible | OK | Warning (outside = alert) |
|---|---|---|---|---|
| temperature_f | °F | 32-120 | 76-82 | 72-86 |
| ph | pH | 0-14 | 6.5-7.5 | 6.0-8.0 |
| ammonia_ppm | ppm | 0-8 | 0 | 0-0.25 |
| nitrite_ppm | ppm | 0-10 | 0 | 0-0.25 |
| nitrate_ppm | ppm | 0-500 | 0-20 | 0-40 |
| tds_ppm | ppm | 0-2000 | 0-400 | 0-600 |

Values outside "plausible" are rejected as typos or sensor glitches.

## Roadmap
1. **Clean-up** (this change): backend removed; JSON module, contract fixtures and
   host tests on main.
2. **Data on the device**: data core, LittleFS storage, partitions, UI reads local data;
   the simulator persists data. Fully useful with no Wi-Fi.
3. **Clock**: NTP + timezone, on-device ages, fixing pre-sync timestamps.
4. **Phone access**: Wi-Fi manager (home network + setup hotspot), `aquarium.local`,
   JSON API, phone page, CSV export, `client_ref` so phone retries are safe.
5. **Bring-up update**: BRINGUP.md checks for storage, clock and the phone page.

Later: microSD storage, sensors (e.g. a waterproof temperature probe), Trends and
Settings screens, updates over Wi-Fi.
