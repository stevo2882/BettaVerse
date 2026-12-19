# Architecture (standalone)

Aquarium HQ v1 runs entirely on the Guition JC3248W535 (ESP32-S3, 16 MB flash,
8 MB PSRAM, 320x480 touch panel). There is no server. Camera processing or heavier
analytics, if ever wanted, would be a separate project.

## Pieces
| Piece | Where | Notes |
|---|---|---|
| Touchscreen UI | `ui.cpp`, LVGL 9, core 1 | Home, Trends, Log and Settings screens, and the fish buddy (`buddy.cpp`) |
| Data core | `metrics.cpp`, `store.cpp`, `api_json.cpp`, `web_api.cpp` (portable C++) | thresholds, readings/care-event log, history and export, the phone API's JSON and routes. No Arduino, LVGL or Wi-Fi, so it is unit-tested on the Mac and used by the simulator |
| Storage | a microSD card (`/sdcard/aquarium-hq`, SPI) when one is in, else LittleFS on flash (`/littlefs`) | the store uses plain C file I/O on a base folder. `card.cpp` (portable) picks it at boot and keeps flash and card in step (roadmap 14). The device password stays in flash |
| Data task | `api_local.cpp`, core 0 | takes saves from the UI queue and writes them, and runs the network side (`net_local.cpp`); the UI reads snapshots under a lock, falling back to the last one if the task is busy |
| Clock | NTP over home Wi-Fi, started from the data task | `TIMEZONE` (POSIX TZ) only affects how times are shown; times are stored in UTC. Records saved before the first sync are dated once it happens (clock records, below) |
| Wi-Fi | `net_local.cpp`: home network + "AquariumHQ" setup hotspot | network and timezone saved on the device (NVS) by the setup page; `config.h` only gives defaults. The hotspot (with a captive-portal DNS) comes on when no network is set, the first join fails for a minute, or the network is gone for 5 minutes, and goes off 2 minutes after joining |
| Phone access | Arduino `WebServer` on core 0, routes in `web_api.cpp` | `http://aquarium.local` (mDNS): a phone page and a setup page (`web_pages.h`, no external files), the JSON API (`docs/api.md`, formats in `docs/contract/`), CSV export streamed from the log |

Threading rule (unchanged): Wi-Fi and HTTP run on core 0 and never call LVGL. The UI
reads data through a mutex-protected snapshot and sends writes through a queue.

## Flash layout
`aquarium_hq_screen/partitions.csv` (the ESP32 core uses it instead of the IDE's
Partition Scheme): two 3 MB app slots (one runs, the other takes updates over Wi-Fi) and about
9.9 MB of LittleFS. LittleFS is formatted on first boot. Temperature every 15 min (~35,000 entries a
year) plus manual tests is roughly 1 MB a year, so years of history fit.

## Data log
`<base>/log/00000001.log`, `00000002.log`, ... (256 KB each). Plain text, one record per line:
```
#aquarium-hq log v1
R,<epoch>,<boot>,<up_s>,<metric>,<value>,<source_type>,<source_id>,<client_ref>
C,<epoch>,<boot>,<up_s>,<event_type>,<amount>,<client_ref>
T,<epoch>,<boot>,<up_s>
V,<epoch>,<boot>,<up_s>,<seg>.<line>
```
- Append-only, flushed and synced per record; a line torn by a power cut is skipped. The
  next record first closes it off with `,torn,,,,,,,,` (not a bare newline: its start can
  look like a whole record with a shorter value). That makes 10+ fields, which no v1 record
  type has, so every v1 firmware skips it; keep v1 record types under 10 fields.
- A write that fails can still leave whole lines (part of an import batch, or a record
  whose fsync failed): the store then reloads the log, so it counts what's on disk and a
  retry doesn't store it twice.
- `epoch` is 0 until the clock is set. `boot` (random per boot) and `up_s` give ages
  within one boot without a clock.
- `T` (clock record, phase 3): written once per boot when NTP first sets the clock; it
  says that boot began at `epoch - up_s`. A record with epoch 0 from that boot is dated
  `boot start + up_s` when read; the old line itself is never rewritten. Records from a
  boot that never got the clock stay undated ("before restart" on screen). Phase 2
  firmware skips `T` lines as an unknown type.
- An entry's id is `<seg>.<line>`: its segment and line number (header = 0). Every line
  counts, also skipped or torn ones, so ids never change; `load_segment`, `read_segment`
  and `append_line` number lines the same way.
- `V` (void, added with Undo): the entry at `<seg>.<line>` is removed. Its line stays;
  it no longer counts as a latest value or last care event (the one before it does, found
  by reading back from the newest segment), and history, trends and the export skip it.
  It still counts for the import duplicate check. Firmware from before Undo skips `V`
  lines, so it would show removed entries again.
- Unknown record types and segments with another version line are skipped and never
  appended to, so newer firmware can extend the format without breaking older data.
- Damaged lines are skipped but still numbered: a line holding a NUL byte (a bad flash or
  card block), a time outside 0 to 2100-01-01, or a `V` pointing at its own line or later
  (a void always follows its entry). CSV imports refuse times from 2100 on for the same reason.
- Status is computed from the thresholds when read, not stored.

## Thresholds
`aquarium_hq_screen/metrics.cpp` is the single source of truth (values carried over from
the old backend's `thresholds.py`).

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
1. **Clean-up** (done): backend removed; JSON module, contract fixtures and
   host tests on main.
2. **Data on the device** (done): data core, LittleFS storage, partitions, UI reads local
   data; the simulator persists data. Fully useful with no Wi-Fi.
3. **Clock** (done): NTP + timezone, local time on screen, clock records that date
   entries saved before the first sync.
4. **Phone access** (done): Wi-Fi manager (home network + setup hotspot), `aquarium.local`,
   JSON API, phone page, CSV export, `client_ref` so phone retries are safe.
5. **Bring-up update** (done): BRINGUP.md walks through storage, the setup hotspot, the
   clock, the phone page, power cuts and a soak; `flash.sh --erase` for a clean start.
6. **Settings and CI** (done): Settings screen (Wi-Fi, clock, storage, uptime, Forget
   Wi-Fi); CI checks the pages' scripts and screenshots every simulator scenario.
7. **Trends** (done): a chart per metric over 7 / 30 / 90 days on the screen and the
   phone page, over the ok / warning bands; `Store::trend` averages long histories
   (`GET /api/trend`), computed in the data task.
8. **CSV import** (done): restore an export from the phone page (`POST /api/import`, in
   100-line pieces); duplicates skipped, so it's safe to repeat. Imported entries are
   `source_type` `import` and never replace newer readings as the latest.
9. **Care on the screen** (done): the Log screen saves feeding, medication, filter
   maintenance and tank clean with one tap; Home and `/api/summary` show the last
   feeding next to the last water change.
10. **Undo** (done): the Log screen offers Undo for 15 s after each save; the phone page
   removes any recent entry (`POST /api/void`). A `V` record marks the entry removed; the
   log is never rewritten.

11. **Temperature probe** (built; the board check is BRINGUP.md 8b): a DS18B20 on
   `PROBE_PIN`, read by its own task on core 0. `probe.cpp` (portable, host-tested)
   rejects error values, shows the median of the last 3 samples live on Home and in
   `/api/summary` (`probe`: `ok` / `missing` / `none`), and stores a `sensor` reading
   every 15 minutes or on a 0.5 F change (about 2 MB a year). No good sample for 30 s:
   the probe is missing, and the last stored temperature is shown with a warning.
12. **Device password** (built; the board check is the release check): optional. Once
   set (phone page, or the setup page), saves and settings from phones need a token from
   `POST /api/login`, sent as `Authorization: Bearer`; viewing stays open. `auth.cpp`
   (portable, host-tested) stores a salted, iterated SHA-256 in `auth.txt` next to the log,
   locks logging in for a minute after 5 wrong passwords, and is removed from the screen
   (Settings) when forgotten. Plain HTTP still: it keeps others on the Wi-Fi from changing
   data, not from watching it. This is the first step towards updates over Wi-Fi.
13. **Updates over Wi-Fi** (built; the first real update is BRINGUP.md section 11): the
   phone page sends `aquarium_hq_screen.ino.bin` to `POST /api/update` (device password
   needed if set). `fw_update.cpp` (portable, host-tested) checks it as it streams in: an
   ESP32-S3 image that fits an app slot and carries Aquarium HQ's marker (`build.sh` checks
   every build has it). The board writes it to the spare app slot, checks the image's own
   SHA-256, and restarts into it. It's kept once it has run a minute on the network; a crash
   before that, or 10 minutes without the network, brings the old firmware back (bootloader
   rollback). USB (`flash.sh`, without `--erase`) stays the way back from anything else.
   The page tells the new firmware from the old by the image's id (the start of that
   SHA-256: the reply names the new one, `/api/status` the running one), not by the build
   stamp, which is only a label (issue #37).

14. **microSD card** (built; the first card is BRINGUP.md section 12): with a card in
   (FAT32 or exFAT), the log lives on it. `card.cpp` (portable, host-tested) decides at
   boot, before the store opens:
   - a card without a log gets flash's log copied byte for byte (into `log.tmp`, compared,
     then renamed), so entry ids, removes and history carry over. Flash keeps its copy;
   - the card missing later: saving goes on in flash (Home: `Card missing`), so the probe
     keeps logging;
   - the card back: entries flash got meanwhile are added to it as imports (deduplicated,
     so a power cut mid-way doubles nothing), and removes done in flash are done on the
     card: on copied entries by id, on ones imported at an earlier return by type, metric or
     event, time and value (#38). Readings saved with no clock all boot can't be imported
     (they have no time) and stay in flash only;
   - a card that can't be written: flash, `Card error`, tried again next boot.
   Flash's `card.txt` notes that the log moved and how far flash has been handed over (and
   flash's log size then, so most boots read nothing extra). A card pulled while running
   shows as a storage error until the next restart.

15. **Fish buddy** (built; simulator and host tests): a betta drawn on Home (in the
   temperature card) whose face shows how the tank is doing, for kids. Tapping it opens its
   own screen: the fish big, its mood and a speech card; tapping the fish there shows the
   next thing it says. `buddy.cpp` (portable, host-tested) reads the snapshot: an alert
   reading makes it "Not well", a warning "Worried", then night (9 PM to 7 AM, local time,
   only with the clock set) "Sleepy", then not fed for 12 hours "Hungry", nothing logged
   "Hello!", else "Happy". It also asks for a water change or a water test after a week, and
   ends with a few betta facts. Statuses come from the device (`metrics.cpp`) as everywhere
   else. The fish is drawn with LVGL shapes, no images, and doesn't move. Its name is
   `FISH_NAME` (`config.h`, default "Bubbles"); naming it from the phone is a later step.

16. **Kid mode** (built; simulator and host tests): with a PIN set, the screen shows only
   the fish buddy (no back button, no nav bar) until a grown-up taps the settings button on
   it and enters the PIN. Then everything is open until "Lock now" (Settings) or 5 minutes
   without a touch. The PIN (4 digits) is chosen twice on the screen (Settings, "Kid mode").
   `kidlock.cpp` (portable, host-tested) keeps a salted hash in flash (`kid.txt`, next to
   `auth.txt`) and makes 5 wrong PINs in a row wait a minute; a damaged file keeps kid mode
   on. Forgotten? The phone page turns it off (`POST /api/kid-mode`, device password if
   set). It keeps young kids out of the log and settings; 4 digits are no security.

Later: more sensors.
