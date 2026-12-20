# Aquarium HQ JSON API (served by the device)

The Guition serves this itself at `http://aquarium.local` (or the IP shown on its screen)
for the phone page and any scripts on the home network. The routes live in
`firmware/aquarium_hq_screen/web_api.cpp`, the JSON in `api_json.cpp`; the example files in
`docs/contract/` fix the formats, and `firmware/tests` checks the code against them. The
simulator serves the same routes at `http://localhost:8080`.

| Method | Path | Purpose | Example |
|---|---|---|---|
| GET | `/`, `/index.html` | phone page (the setup page while only the hotspot is up) | |
| GET | `/setup` | Wi-Fi and timezone setup page | |
| GET | `/api/summary` | latest value per metric with status and age, last water change and feeding, the temperature probe (`probe`) | `summary_ok.json`, `summary_empty.json` |
| GET | `/api/readings?metric=ph&limit=50` | readings, newest first (`metric` optional, `limit` 1-200, default 50) | `readings_recent.json` |
| GET | `/api/trend?metric=ph&days=30` | one metric's history for a chart, oldest first (`metric` required, `days` 1-365, default 30). Over 96 readings are averaged into 96 time slices (`averaged`); `min`, `max` and `latest` are the raw readings; `undated` counts entries that can't be placed in time | `trend.json`, `trend_empty.json` |
| GET | `/api/care-events?limit=50` | water changes, feedings etc., newest first | `care_recent.json` |
| POST | `/api/readings` | add a reading | body `reading_post.json`, reply `saved.json` |
| POST | `/api/care-events` | log a care event | body `care_post.json`, reply `saved.json` |
| POST | `/api/void` | undo / remove a reading or care event by its `id`: 201, or 200 with `duplicate` if already removed, 404 if there's no such entry | body `void_post.json`, reply `saved.json` |
| GET | `/api/export.csv` | everything, oldest first, for a spreadsheet or script | `export.csv` |
| POST | `/api/import?line=2&done=1` | restore from a CSV (`Content-Type: text/csv`): the header line, then at most 500 rows. Columns are found by name (`type`, `metric_or_event`, `value`, and `epoch` or `time_utc`; `unit` is checked if given). `time_utc` is `2024-12-04T08:13:20Z` or `2024-12-04 08:13:20` (UTC), optionally with fractional seconds and a UTC offset (`+05:00`, `-0330`); a day the month lacks or anything else after the time makes the row `undated`, and a time from 2100 on is `rejected`. Rows already on the device (same type, metric or event, time and value) are counted as `duplicates`, rows without a time as `undated`; bad rows as `rejected`, with the first 5 reasons by file line (`line`: the first row's line in the file). `done=1` on the last piece frees the duplicate index | body `export.csv`, reply `import_result.json` |
| GET | `/api/metrics` | metric keys, labels, units and ranges (from `metrics.cpp`), care event types | |
| GET | `/api/status` | Wi-Fi (incl. `problem`: why joining failed, e.g. `wrong password?`), hostname, timezone, clock, uptime, storage use (`storage`: `ok`, `records`, `segments`, `bytes`, `where`: `card` or `flash`, `card`: `none`, `ok`, `missing` (the log moved to a card that isn't in: saving to flash) or `failed` (a card is in but can't be used)), whether a device password is set (`password_set`), whether kid mode is on on the screen (`kid_mode`), this firmware's build stamp (`firmware`, a label: it can stay the same across builds) and image id (`firmware_id`: 16 hex digits, the start of the SHA-256 the build appends to the image; it changes with any change to the code), and whether it takes updates over Wi-Fi (`updates`) | |
| GET | `/api/wifi/scan` | nearby networks (takes a few seconds) | |
| POST | `/api/wifi` | `{"ssid", "password", "timezone"}`: save and join a home network. An empty password for the saved network keeps its password; a timezone-only change doesn't reconnect | |
| POST | `/api/login` | `{"password"}`: the device password's token, for the `Authorization` header. 401 for a wrong password; after 5 wrong ones in a row, 429 for a minute (and again after each further wrong one). 400 if no password is set | reply `login.json` |
| POST | `/api/update` | a firmware update: the body is the file itself (`aquarium_hq_screen.ino.bin` from `build.sh`, `Content-Type: application/octet-stream`, at most 3 MB). Needs the device password's token if one is set. It must be an ESP32-S3 image built from Aquarium HQ, and arrive whole; the board then checks the image's own SHA-256, replies, and restarts into it about 1.5 s later. 400 for a file it refuses, 503 if the flash write fails (the running firmware is untouched either way) | reply `update.json`; its `firmware_id` is the new image's id (`null` for an image without a SHA-256 appended). Once `/api/status` shows that id, the new firmware runs; the old id back means it rolled back |
| POST | `/api/kid-mode` | `{"on": false}`: turn kid mode off (the screen shows only the fish buddy while it's on), for a forgotten PIN. It's only turned on on the screen, where the PIN is chosen: `{"on": true}` is 400. Needs the device password's token if one is set. Reply `{"ok": true, "kid_mode": false}` | |
| GET | `/api/settings` | the tank's and the fish's names, the GPIO the temperature probe is read on (`probe_pin`, `null`: no probe) and the ones it can be (`probe_pins`). Open to read, like every GET | `settings.json` |
| POST | `/api/settings` | change any of `tank_name` (1-24 characters), `fish_name` (1-16) and `probe_pin` (one of `probe_pins`, or `null`); the others stay. Names are printable ASCII (the screen's font has no accents or emoji), without a space at either end. All or nothing: 400 if one isn't accepted. The screen and the probe follow within seconds, no restart. Needs the device password's token if one is set | reply `settings.json` |
| POST | `/api/password` | `{"password"}`: set or change the device password (8-64 printable ASCII characters), or remove it (`""`). Needs the current token if one is set. The reply's `token` replaces every earlier one (`""` once removed) | reply `login.json` |

Errors are `{"ok": false, "error": "..."}` (`error.json`) with status 400 (bad input),
401 (a device password is set: log in), 404, 405, 415 (a form-encoded body, see below),
429 (too many wrong passwords) or 503 (storage failed; nothing was saved).

POST bodies are JSON (`Content-Type: application/json`; `text/plain` or none also work) or,
for `/api/import`, CSV (`text/csv`). A body sent as `application/x-www-form-urlencoded`,
which is what `curl -d` sends without `-H`, gets 415: the board's web server turns such a
body into form fields and passes nothing on, so it's refused the same way everywhere.

## Conventions
- Every reading has `source_type` (`sensor` / `manual` / `import`, default `manual`) and a
  `source_id` (default `phone`): 1-40 characters of letters, digits and `. _ : -`.
- The device assigns the unit from the metric and computes `status`
  (`ok` / `warning` / `alert`) from the thresholds in `metrics.cpp`. A `unit` or `status`
  sent by a client is ignored. Values outside the plausible range are rejected (400).
- Ages are given in seconds (`age_seconds`), so clients need no date handling. `time` is
  the UTC epoch. Both are `null` for an entry saved before a restart while the clock
  wasn't set (it can't be dated).
- `client_ref` (optional, 1-40 characters like `source_id`) makes a POST safe to retry:
  sending the same `client_ref` again (from the same `source_id`, for readings) stores
  nothing and replies `{"ok": true, "duplicate": true}` (200 instead of 201). The device
  remembers the last 128 refs, across restarts.
- Readings and care events carry an `id` (`"<segment>.<line>"`, where the entry is in the
  device's log; it never changes). `POST /api/void` with it removes the entry: the log
  line stays, a void record is added after it. A removed entry no longer counts as the
  latest value or last care event (the one before it does), and is left out of the
  history, trends and the CSV export. Importing an old export doesn't bring it back.
- `probe` in the summary is the temperature probe: `none` (none seen since the device
  started, or none fitted), `ok` (then `temperature_f` is its live value, `source_type`
  `sensor`, a few seconds old) or `missing` (it stopped answering: `temperature_f` is the
  last stored reading). A working probe stores a reading (`source_id`: its address) every
  15 minutes, or sooner when the temperature moves by 0.5 °F.
- The CSV's `unit` column is UTF-8 (`°F`); `status` is computed with today's thresholds.
- Imported readings get `source_type` `import` (their `source_id` is kept) and a
  `client_ref` starting `csv:`. An imported entry only becomes a metric's latest value
  (or the last water change) if it's newer than what the device has; `/api/readings`
  and `/api/care-events` list by time, so old imports don't hide new entries.
  Importing the same file twice, or the device's own export, stores nothing.
- Firmware updates (`POST /api/update`) go to the spare app slot; the running firmware is
  never touched. After the restart the new firmware is kept once it has run for a minute
  and reached the home network (or answered a phone). If it crashes first, or never gets
  there within 10 minutes, the board goes back to the old firmware by itself.
  `curl -H "Authorization: Bearer $TOKEN" --data-binary @aquarium_hq_screen.ino.bin -H "Content-Type: application/octet-stream" http://aquarium.local/api/update`
- Device password (optional; none on a new device). Once set, every POST except
  `/api/login` needs `Authorization: Bearer <token>`, with the token from `POST /api/login`
  (or from setting the password); otherwise 401. Reading (every GET, the CSV export too) stays
  open. The token stays good across restarts until the password changes or is removed. The
  device stores only a salted, iterated SHA-256 of the password. Forgotten: remove it on the
  screen (Settings), since whoever can touch the device is trusted. It's plain HTTP, so
  anyone who can watch your Wi-Fi traffic can see the token: keep Aquarium HQ on your home
  network and never forward a port to it.
  `curl -H "Authorization: Bearer $(curl -s -H 'Content-Type: application/json' -d '{"password":"..."}' http://aquarium.local/api/login | sed 's/.*"token":"\([0-9a-f]*\)".*/\1/')" ...`

Changing a format? Update the example in `docs/contract/`, `api_json.cpp` (and
`web_api.cpp` for routes), the tests in `firmware/tests/` and `firmware/e2e/api/`, and this file
in the same commit. `node firmware/tools/lint.js` checks that the route table above matches
`web_api.cpp`, that every route is tested, and that every example here exists and is tested.
