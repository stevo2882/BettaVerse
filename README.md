# Aquarium HQ

Monitoring for a betta tank: a Python backend that stores water readings and care
events, and an ESP32-S3 touchscreen (Guition JC3248W535) that shows them and lets
you log manual tests.

```
 sensors / manual tests            Wi-Fi (HTTP + JSON)
 ┌───────────────────────┐        ┌──────────────────────────┐
 │ firmware/ (Arduino,   │ ─────► │ backend/ (FastAPI +      │
 │ LVGL touchscreen)     │ ◄───── │ SQLite, runs on a Mac    │
 └───────────────────────┘        │ or Pi on the home LAN)   │
                                  └──────────────────────────┘
```

The backend doesn't care where a reading came from; every measurement is stored with
its source, timestamp, unit, and status.

| Directory | What | Start here |
|---|---|---|
| `backend/` | FastAPI + SQLite + Pydantic, pytest suite | `backend/README.md` |
| `firmware/` | Arduino IDE 2 sketch (LVGL 9) for the JC3248W535 | `firmware/README.md` |
| `docs/` | API reference | `docs/api.md` |

## Quick start
```
cd backend
python3 -m venv .venv && source .venv/bin/activate
pip install -r requirements.txt
pytest
uvicorn app.main:app --reload --host 0.0.0.0
```
Then follow `firmware/README.md` to build and flash the touchscreen.

## Status
- Backend: working, 17 tests passing.
- Firmware: Home and Log screens written and compile-checked on a host against LVGL 9.2.2
  and ArduinoJson 7.2 with stubbed hardware parts; not yet run on the board.
  Trends and Settings tabs are not built yet.
- No authentication yet; keep the server on your home network.
