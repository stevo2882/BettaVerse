# Aquarium HQ

Betta tank monitoring that runs entirely on one ESP32-S3 touchscreen (Guition JC3248W535,
Arduino framework, LVGL 9). **Everything runs on the board;** there is no server.
It stores its own data (microSD card, or LittleFS on flash without one) and serves phones over Wi-Fi (HTTP + JSON).
Design: `docs/architecture.md`. Every reading keeps `source_type`
(sensor / manual / import), `source_id`, a timestamp, unit and status.

Don't add a server or anything else Aquarium HQ would need to run off the board.

## Commands
- UI simulator (runs the firmware's real `ui.cpp` in an SDL window):
  `cd firmware/simulator && cmake -B build && cmake --build build -j && ./build/aquarium_sim`
  Try states with `AQUARIUM_SCENARIO=ok|warning|alert|empty|offline|storagefail|noclock|setup|probe|probemissing`
  (`AQUARIUM_PROBE=1`: a fake temperature probe with saved data too, on GPIO 17, read unless
  `AQUARIUM_PROBE_PIN=-1` or the phone page says otherwise; `AQUARIUM_PASSWORD=...`: a
  device password set at start; `updating`: the firmware update overlay; after an update the
  simulator acts out the restart, `AQUARIUM_UPDATE_ROLLBACK=1` as a rollback; `card` /
  `cardmissing`: the log on a microSD card / the card missing; `AQUARIUM_CARD=<folder>`: a card in
  the slot, without a scenario, running the real `card.cpp`; `AQUARIUM_TREND_DELAY_MS=200`: Trends
  answered late, as on the board).
  Without a scenario it keeps data in `build/sim-data` (override with `AQUARIUM_DATA`).
  It also serves the phone page and API at `http://localhost:8080` (`AQUARIUM_HTTP_PORT`).
  `AQUARIUM_SCREEN=trends|log|settings|buddy` (`buddy`: the fish buddy; `AQUARIUM_FISH_NAME=...` names it, `AQUARIUM_TANK_NAME=...` the tank; `AQUARIUM_KID_PIN=1234`: kid mode on), `AQUARIUM_SCREENSHOT=x.png` (or `.bmp`), `AQUARIUM_TAPS="Fed;wait;Undo"`
  (button texts, `x,y` points, `wait`, or `remove:<metric>` as the phone's Remove; a missing button exits 2) script it. `AQUARIUM_NOW=<epoch>`
  fixes the clock and boot id; screenshot runs use virtual time, so frames repeat byte for byte.
  `firmware/simulator/smoke.sh` screenshots every scenario and compares each with its golden PNG in
  `firmware/simulator/goldens/`, pixel for pixel (frames match on macOS and Linux), then pings the
  phone server (CI runs it). A changed frame fails with `NAME-diff.png` (changed pixels red). After
  an intended UI change: `UPDATE_GOLDENS=1 firmware/simulator/smoke.sh`, look at the changed PNGs,
  and commit them with the change. Prefer button texts over `x,y` in new taps.
- Firmware host tests (portable code, no board needed):
  `cd firmware/tests && cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure`
  They use doctest (`TEST_CASE`, `CHECK`; helpers in `tests/support/test_support.h`) and build with
  `-Werror`. One binary's matching cases: `./build/test_store -tc="*void*"`. doctest can't decompose
  `a && b` or ArduinoJson values inside `CHECK`: write `CHECK((a && b))`. `test_web` cases share
  one store in file order, so run that binary whole. `test_durability`: power-loss and full-flash
  sweeps, v1 log fixtures, threads. `test_edges`: thresholds generated from `metrics.cpp`, entry ids,
  field limits, CSV import edge cases, and randomized export/import round-trips (fixed seed).
  With ASan + UBSan (CI's `sanitizers` job): `cmake -B build-asan -DSANITIZE=address,undefined`,
  then build and ctest `build-asan` the same way. Leak checks only run on Linux (CI).
  Coverage of the portable files (clang; CI's `coverage` job): `cmake -B build-cov -DCOVERAGE=ON
  -DCMAKE_CXX_COMPILER=clang++`, build it, then `node ../tools/coverage.js build-cov [--html out]`. It fails if
  a file's line or branch coverage drops more than 0.5 points below `tests/coverage-baseline.json`: test new
  code. When coverage rises, rerun with `UPDATE_BASELINE=1` and commit the baseline with the change.
  Fuzz targets (`tests/fuzz/`: `fuzz_log` damaged logs, `fuzz_csv` imports, `fuzz_web` phone requests)
  run their seeds plus 300 fixed mutations as host tests (`fuzz_*_seeds`). Shake one harder without
  libFuzzer: `./build-asan/replay_log -runs=20000 -seed=3 fuzz/seeds/log` (a failing input is saved as
  `crash-log-N`). Real libFuzzer: `-DFUZZ=ON -DCMAKE_CXX_COMPILER=clang++` (Linux clang; not Apple's).
  Data races: `cmake -B build-tsan -DSANITIZE=thread`. A crash or race found this way is a bug:
  regression test and fix (see "Checks for each change").
- Nightly CI (`.github/workflows/nightly.yml`, only when main changed): fuzzing 3 min per target
  (corpus cached), TSan, Firefox (`PW_FIREFOX=1 npx playwright test --project=firefox`), host tests
  10 times and Playwright 3 times. A crash uploads `fuzz-crash-<target>`: replay it with
  `build/replay_<target> <file>`.
- ESP32 compile (pinned toolchain in `firmware/.arduino`, same as CI): `firmware/tools/build.sh [sketch]`
- Flash + serial monitor (needs the board): `firmware/tools/flash.sh [--erase] <sketch> [port]`
  (`--erase` wipes stored readings and the saved Wi-Fi first; never run it unasked)
- Board smoke test (needs the board on the home network; never CI): `firmware/tools/board_smoke.sh
  [--writes] [--record] [host]` (default `aquarium.local`; local hosts only). Read-only unless `--writes`,
  which saves, retries and removes one reading and one care event (`smoke-<time>`;
  `BOARD_PASSWORD=...` for a board with a device password). `--record` writes
  `docs/test-runs/<date>-<commit>.md` with the release checklist (`docs/test-runs/TEMPLATE.md`) to tick;
  records hold the network and readings, so they are gitignored: never commit one.
  Its host check (`--check-host HOST`: localhost, `*.local`, loopback or private IPv4 only) has a
  no-network test, `firmware/tools/board_smoke.test.sh` (CI's lint job).
  Its tests are `firmware/e2e/board/` (the `board` project, only when `BOARD_URL` is set).
- Host tests include `pages` (needs node): `web_pages.h` scripts parse and every `$('id')` exists.
- Playwright tests (plain JS, dev-only; build the simulator first):
  `cd firmware/e2e && npm ci && npx playwright install chromium webkit && npm test`. Each test starts
  its own simulator on a free port (SDL dummy driver, temp data, fixed clock;
  `test.use({ scenario: 'ok' })` for seeded data), so they run in parallel. Projects: `api` (request
  client), `iphone` (WebKit) and `android` (Chromium) for `pages/` (real pages, some API replies
  stubbed) and `journeys/` (real simulator, incl. phone -> restart -> screen golden
  `e2e/goldens/phone_to_screen.png`; `UPDATE_GOLDENS=1` rewrites it). Browser tests fail on any request
  to another host or a console error. On macOS 14 Playwright's WebKit is frozen and won't start:
  run `npx playwright test --project=api --project=android` there; CI runs all three.
  `npm run lint:pages`: ESLint (ES2017, browser globals) on `web_pages.h` scripts, reported at
  their `web_pages.h` line. After changing a route, update `firmware/e2e/api/` too; after changing
  `web_pages.h`, run the browser tests.
- Web installer and releases: `firmware/installer/index.html` (the page) and `node firmware/tools/make_site.js
  VERSION SITE_DIR` (adds ESP Web Tools, the firmware files and the manifest; offsets come from
  `partitions.csv`). It refuses when `config.h` exists: that build may hold a Wi-Fi password, and
  this one is public, so never work around it. Tests: `cd firmware/e2e && npx playwright test --project=installer`.
  `.github/workflows/release.yml`, run by hand from main with a version, publishes the site and a GitHub release;
  never run it unasked.
- Project-rule lint (node, no install; CI runs it first): `node firmware/tools/lint.js`. It checks the
  rules below that compilers miss: font charset in firmware strings, offline/plain-HTTP pages, one
  source for thresholds, `#ifndef` defaults for settings, untracked `config.h`, font lists in sync,
  contract JSON (each example named in `docs/api.md` and read by a test), routes (`web_api.cpp`, the
  `docs/api.md` table, the 405 list and both test suites agree), sketch names. After changing `lint.js`,
  run `node firmware/tools/lint.test.js`.
  A PR touching `partitions.csv` also needs the `partitions-change` label (`partitions.yml`).

## Checks for each change
Run the lint (`node firmware/tools/lint.js`) before committing anything under `firmware/`, and
`build.sh` before committing firmware. Then, by what changed (commands above):

| Change | Run locally | CI adds |
|---|---|---|
| Portable C++ (`metrics`, `store`, `api_json`, `web_api`, `probe`, `auth`, `fw_update`, `card`, `buddy`, `kidlock`, `settings`) | host tests, ASan build | sanitizers, coverage ratchet, ESP32 compile; nightly fuzz, TSan |
| Log format or reading (`store.cpp`) | the above, `-tc="*durability*"`, a `replay_log -runs=20000` | the same; a new record type also needs a fixture folder |
| A route or JSON format | host tests, Playwright `api` | lint `routes`/`contract` rules |
| `ui.cpp` | rebuild the simulator, `smoke.sh` (goldens) | smoke, journeys incl. the screen golden |
| `web_pages.h` | `npm run lint:pages`, Playwright `api` + `android` | WebKit (iPhone); nightly Firefox |
| `net_local.cpp`, `api_local.cpp`, `.ino`, `partitions.csv`, LVGL config | `build.sh` | ESP32 compile only: the release check on the board is due (BRINGUP.md 10) |
| `installer/`, `make_site.js` | Playwright `installer` | the site built from the real firmware; BRINGUP.md 13 on a board |
| `lint.js`, workflows, test tools | `node firmware/tools/lint.test.js`; `board_smoke.test.sh` for `board_smoke.sh`; for a workflow, its first run on the PR | |

**Every bug fix adds a test** at the lowest layer that shows the bug (host test before
Playwright, Playwright before the board), named after the bug:
`TEST_CASE("regression: <what went wrong>")` or `test('regression: ...')`. It must fail without
the fix: check that (revert the fix, run it, restore) before committing. After restoring, `touch`
the file before rebuilding: make can miss a change within the same second and keep the reverted
build. Crashes from fuzzing
and races from TSan are bugs like any other.

**Flaky tests are bugs.** Retries stay 0 (Playwright and ctest). A test that fails only
sometimes (often found by the nightly repeats) is fixed in its own PR. If it can't be fixed
yet, disable it (`test.fixme(...)`, or doctest `* doctest::skip()`) with a link to an open
issue saying why; never rerun until it passes.

## Layout
- `firmware/aquarium_hq_screen/` : `.ino` (display, touch, LVGL setup), `ui.cpp` (screens),
  `api.h` (what the UI sees), `api_local.cpp` (board data task: LittleFS, save queue; probe task),
  `net_local.cpp` (board: Wi-Fi, setup hotspot, mDNS, NTP, web server), `local.h` (glue between
  the two), `metrics.cpp/.h` (thresholds, single source), `probe.cpp/.h` (temperature probe logic, portable),
  `auth.cpp/.h` + `sha256.cpp/.h` (device password, portable),
  `fw_update.cpp/.h` (checks firmware updates over Wi-Fi and gives each image its id, portable),
  `card.cpp/.h` (microSD card or flash for the log, keeps them in step; portable),
  `buddy.cpp/.h` (the fish buddy's mood and what it says, from a snapshot; portable),
  `kidlock.cpp/.h` (kid mode's PIN, kept in flash; portable),
  `settings.cpp/.h` (names and the probe's pin from the phone page, kept in flash; portable),
  `store.cpp/.h` (on-device log, portable),
  `api_json.cpp/.h` (the phone API's JSON), `web_api.cpp/.h` (its routes, portable),
  `web_pages.h` (phone and setup pages), `partitions.csv`, `config.example.h`
- `firmware/bringup_test/` : standalone panel/touch/Wi-Fi hardware check (no LVGL)
- `firmware/tests/` : desktop tests for portable code, against `docs/contract/`; `fixtures/logs/` old logs;
  `fuzz/` fuzz targets and their seeds
- `firmware/tools/` : `env.sh` (pinned versions, FQBN), `build.sh`, `flash.sh`, `board_smoke.sh` (+ `board_smoke.test.sh`), `lint.js` (+ `lint.test.js`), `coverage.js`,
  `check_bin.js` (run by `build.sh`: the built `.bin` is one updates over Wi-Fi accept)
- `firmware/lv_conf.board.h` : the board's LVGL config; `firmware/BRINGUP.md` : new-board checklist
- `firmware/e2e/` : Playwright tests (`api/`, `pages/`, `journeys/`, `goldens/`; `fixtures.js` starts the
  simulator), `lint-pages.js`
- `firmware/simulator/` : desktop harness, own `lv_conf.h`; `sim_api.cpp` runs the real store on a Mac folder,
  `sim_http.cpp` serves the real `web_api.cpp` on localhost
- `docs/architecture.md` : design, thresholds table, features; `docs/api.md` : the device's
  JSON API; `docs/contract/` : example JSON/CSV the host tests check

## Data rules
- Thresholds (units, plausible limits, ok/warning/alert ranges) live only in `metrics.cpp`.
  Everything else (status, validation, the Log screen hint) reads them; don't copy them.
- The device assigns units and computes status itself; never trust them from a client
  (phone page or script). Reject values outside the plausible range.
- Saves must be safe to retry: POSTs from phones carry `client_ref`; a repeat stores nothing.
  CSV imports are deduplicated by type, metric/event, time and value instead (`Store::import_rows`).
- Imported rows (`source_type` import, `client_ref` `csv:...`) are appended with old times, so log
  order isn't always time order: `recent()` merges them by time, `trend()` doesn't stop on them, and
  they only become a metric's latest if newer. Keep that in mind when reading the log.
- Undo / remove appends a `V` record (`Store::void_entry`); never delete or rewrite log lines.
  Entry ids are `segment.line`, so every physical line counts, torn and skipped ones too: keep the
  numbering in `load_segment`, `read_segment` and `append_line` the same (both readers use
  `next_line()`, which also handles NUL bytes). `test_durability` checks this at every byte a power
  cut or a full flash could stop at (`Store::set_write_fn` is its hook); `fuzz_log` checks it on
  damaged logs.
- `firmware/tests/fixtures/logs/` are logs as firmware wrote them: never edit them. A new record
  type or format version gets a new fixture folder and a "format" test case, so data on boards
  keeps loading after firmware updates.
- Changing a JSON format or route means updating `docs/contract/`, `api_json.cpp` / `web_api.cpp`,
  `firmware/tests/`, `firmware/e2e/api/` and `docs/api.md` in the same commit (and `web_pages.h` if the pages use it);
  the lint's `routes` and `contract` rules fail CI if one is missing.
- Adding a metric touches: `api.h` (`MetricId`), `metrics.cpp` (`SPECS`, incl. its label), `ui.cpp`
  (`LOGM` stepper settings, `TRM` Trends chips, value formatting in `apply_metric`), the simulator's seed data in
  `sim_api.cpp`, `docs/contract/summary_ok.json`, and the host tests. The phone page reads
  metrics from `/api/metrics`.
- Storage: `store.cpp` writes plain-C files under a base folder (`/littlefs` on the board,
  or `/sdcard/aquarium-hq` with a microSD card in). `card.cpp` picks the folder at boot: a
  first card gets a byte-for-byte copy of flash's log (entry ids carry over); with the card
  missing, saving goes on in flash, and those entries go onto the card later as imports.
  Never move or delete the log in flash: it's the fallback. The device password stays in flash. The log format is versioned (`docs/architecture.md`):
  never change v1 lines in place; add new record types or a v2, so data on boards survives
  firmware updates. Changing `partitions.csv` offsets or sizes erases boards' data.
- The device's own records are appended in time order (`recent()` relies on it): take a
  record's `Now` while holding the store lock, and seed test data oldest first.
- Records store epoch 0 until the clock is set, plus boot id and uptime; keep that working.
  A `T` clock record (once per boot, when NTP first sets the clock) dates that boot's
  clockless records when read; never rewrite old lines to fix their times.
- Times are stored in UTC; `TIMEZONE` (POSIX TZ, `config.h`) only changes how they're shown.
- Clients get ages in seconds (`age_seconds`), so the phone page needs no date maths.
- Device password (`auth.cpp`, optional): with one set, every POST except `/api/login`
  needs `Authorization: Bearer <token>` (checked in `web_handle`; a new write route goes in
  its `needs_password` list); GETs stay open. Only a salted hash is stored (`auth.txt`).
  The screen can always remove it. Kid mode's PIN (`kidlock.cpp`, `kid.txt`) also stays in
  flash; a phone can turn kid mode off (a forgotten PIN), only the screen turns it on. It's plain HTTP: keep Aquarium HQ on the home network;
  never expose it to the internet.
- Names and the probe's pin (`settings.cpp`, `settings.txt`, in flash): `config.h` values are
  only defaults, a saved one wins. A setting people should be able to change belongs here, not
  only in `config.h`: the public firmware is built without one. The UI and the probe task read a
  copy (`api_get_settings`), never `Settings` itself.
- The web pages work offline (the hotspot has no internet): no CDNs or external files, and
  plain HTTP, so no `crypto.randomUUID` or other secure-context-only browser APIs.

## Firmware constraints (do not break these)
- Panel is 320x480 portrait, native orientation. It has no hardware rotation and only supports
  full-frame updates, so LVGL runs in FULL render mode. Keep screens mostly static; avoid large animations.
- Arduino requires the sketch folder name to match the `.ino` name (`aquarium_hq_screen`).
- Board settings: ESP32S3 Dev Module, PSRAM = OPI PSRAM, 16MB flash. The draw buffer lives in PSRAM.
- Wi-Fi, HTTP (client or server) and other blocking network work run in tasks on core 0. Never call
  LVGL from them; the UI reads data through `api_get_snapshot()` (mutex-protected copy) and sends
  writes through the queue. Shared data (the store) is mutex-protected.
- Built-in Montserrat fonts here: 12, 14 (default), 16, 24, 48. Stick to ASCII plus the degree sign
  and `LV_SYMBOL_*` icons. Characters like the middle dot or em dash are missing from the font.
- The board's LVGL config is `firmware/lv_conf.board.h` (`build.sh` copies it to `libraries/lv_conf.h`;
  IDE users copy it to their Arduino `libraries/` folder). The simulator has its own
  `simulator/lv_conf.h` (32-bit colour, SDL on). Don't mix them. Keep their font lists in sync.
- LVGL halts when its memory pool (`LV_MEM_SIZE`, in PSRAM) runs out. `smoke.sh` fails when a
  screen's peak in the simulator passes 3/4 of the board's pool.
- Updates over Wi-Fi need `FwUpdate::MARKER` in every build (`build.sh` checks it) and
  the two app slots in `partitions.csv`. Never make a build that can't take the next
  update: test it in the simulator, and the first time on a board with USB at hand
  (BRINGUP.md 11).
- Keep code portable where it can be (no Arduino/LVGL/Wi-Fi in the data core) so it runs in
  host tests and the simulator; keep Arduino-specific parts thin.
- `firmware/aquarium_hq_screen/config.h` holds Wi-Fi credentials and is gitignored. Only edit
  `config.example.h`, and give every new setting an `#ifndef` default in the code so older
  `config.h` files still build. Never commit secrets.

## Verification limits
Claude Code can run the firmware host tests, compile both sketches for the ESP32
(`firmware/tools/build.sh`, needs `brew install arduino-cli`), and build/launch the simulator.
It cannot flash or run the board unless one is plugged in. Never claim firmware was tested on
hardware; say what was verified (host tests, ESP32 compile, simulator) and what still needs a
real-board check (BRINGUP.md). After a change to `net_local.cpp`, `api_local.cpp`, the `.ino`,
`partitions.csv` or the LVGL config, say the release check (BRINGUP.md section 10) is due.

## Git
Small, focused commits. Use a branch and open a PR for each feature, based on main. Describe what
was verified, following `.github/pull_request_template.md` (what changed, bugs fixed with their
regression tests, what was verified, what still needs the board).
