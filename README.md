# Aquarium HQ

Monitoring for a betta tank that runs entirely on one ESP32-S3 touchscreen
(Guition JC3248W535). No Raspberry Pi, no always-on computer: **the Guition is the
computer.** It shows the tank's status, lets you log water tests, water changes and feedings,
stores the history on its own flash, and (planned) serves a small web page so a phone
on the same Wi-Fi can see and add readings.

```
 touchscreen (LVGL)          phone browser
        │                         │  Wi-Fi: http://aquarium.local (planned)
 ┌──────┴─────────────────────────┴──────┐
 │ Guition JC3248W535 (ESP32-S3)         │
 │  UI  ·  data store (LittleFS)  ·  HTTP │
 └────────────────────────────────────────┘
```

| Directory | What | Start here |
|---|---|---|
| `firmware/` | Arduino sketch (C++, LVGL 9), simulator, host tests, build/flash scripts | `firmware/README.md` |
| `docs/` | Architecture and roadmap, JSON formats | `docs/architecture.md` |

Python is optional: fine for Mac-side tools (data analysis, scripts), never needed to
run Aquarium HQ.

## Status
Moving to the standalone design in phases (see `docs/architecture.md`):
- Done: Home and Log screens, on-device storage (readings and water changes on the
  board's flash, kept across restarts), clock over NTP (local time on screen; entries saved
  before the first sync get dated afterwards), phone access over Wi-Fi (`http://aquarium.local`:
  summary, logging, history, CSV export; setup hotspot for joining the home network),
  Trends and Settings screens, CSV import, care events (feeding, medication, filter,
  tank clean) on the screen, undo on the screen and remove on the phone, desktop simulator on the same storage and web code, ESP32
  build in CI, bring-up test sketch, host tests.
- Next: run `firmware/BRINGUP.md` on the real board; later microSD and sensors.
- Not yet run on the real board (`firmware/BRINGUP.md` is the day-one plan).
