# Bring-up checklist for a new board (Guition JC3248W535)

Work top to bottom. Each step checks one layer (hardware, storage, Wi-Fi, clock, phone),
so when something fails you know which layer it is. Commands run from the repo root on
your computer (macOS is assumed). Fill in the blanks as you go.

## 0. Before the board arrives
- [ ] `brew install arduino-cli node` and run `firmware/tools/build.sh` once (installs the
      pinned toolchain, ~5 GB, and proves both sketches compile).
- [ ] Dry run in the simulator so you know what "right" looks like (see
      `firmware/simulator/README.md`): run it, open `http://localhost:8080`, log
      a reading from the page and watch the window update. `AQUARIUM_SCENARIO=setup` shows
      the hotspot screen and setup page.
- [ ] `config.h` is optional. Without it the board starts the setup hotspot and you join
      Wi-Fi from a phone (the normal way, and what step 4 tests). To skip that, copy
      `firmware/aquarium_hq_screen/config.example.h` to `config.h` and set `WIFI_SSID` /
      `WIFI_PASS` (a **2.4 GHz** network; the ESP32-S3 can't see 5 GHz) and `TIMEZONE`.
- [ ] A USB-C cable that carries **data** (many charge-only cables don't), and a phone
      on the home Wi-Fi.

## 1. Power and USB
- [ ] Plug in. The factory demo (if any) shows: backlight, panel and power are alive.
- [ ] A port appears: `ls /dev/cu.usbmodem*`. None? Try another cable/port.

## 2. Hardware test sketch
```
firmware/tools/flash.sh bringup_test
```
If upload can't connect: hold **BOOT**, tap **RST**, release **BOOT**, run it again.
After uploading, tap **RST** once if the serial monitor stays blank. Ctrl-C leaves the
monitor.

**Serial report**: expect
| Line | Good | If not |
|---|---|---|
| `PSRAM:` | `found, ~8192 KB` | Tools/FQBN PSRAM must be OPI; nothing else will work without it |
| `Flash:` | `16 MB` | Wrong flash size setting |
| `Reset:` | `power-on` or `USB` | `brownout`: weak USB port/cable. `panic` loops: note the backtrace |
| `Display: OK`, `Touch: OK` | both OK | Display fail: PSRAM or driver/GFX version. Touch fail: I2C 0x3B |

**Panel pattern**: check and note
- [ ] Bars read **R G B W Y C M K** left to right.
      Red and blue swapped = colour order (BGR); speckled/garbled colours = byte order.
- [ ] Red + green border visible on **all four** edges (missing edge = offset/size issue).
- [ ] TL / TR / BL / BR in the matching corners (mirrored = rotation/scan direction).
- [ ] Grey ramp is smooth (banding is normal for 16-bit colour).
- [ ] Which edge is the USB port on? ____ (decides how the board gets mounted)
- [ ] `Full-frame flush:` time: ____ ms. Under ~50 ms is fine for this UI.

**Wi-Fi scan**: your network listed? RSSI: ____ dBm (better than -70 is comfortable).

**Touch**: tap the screen, then tap each of the 5 targets.
- [ ] `Touch: PASS` (all within 15 px). Worst error: ____ px.
      Failing with a consistent offset, swapped x/y or mirrored axis = touch mapping;
      the serial log has each tap's coordinates to work out the fix.
- [ ] Free-draw: lines follow your finger with no gaps or ghost touches.

Stop here if anything in step 2 failed: the app needs all of it.

## 3. The app: first boot and storage
Erase the board the first time, so nothing left over from the factory demo or an older
partition layout gets in the way:
```
firmware/tools/flash.sh --erase aquarium_hq_screen
```
(Later uploads: the same without `--erase`; that keeps readings and the saved Wi-Fi.)
The first boot formats the data partition, which can take 10-20 s with a dark screen.

**Boot log**: expect, in order
```
[sys] Aquarium HQ starting (reset: ...)
[sys] UI built: heap ... KB free (min ...), PSRAM ... KB free, LVGL ~52/248 KB (its pool is in PSRAM) ..., loop stack ... bytes never used (of 8192)
[store] LittleFS: 8 KB used of ~10000 KB
[store] loaded 0 records from 0 segments (0 KB)
```
then, without Wi-Fi in `config.h`:
```
[wifi] no home network set
[wifi] setup hotspot 'AquariumHQ' on, page at http://192.168.4.1/setup
```
or, with it:
```
[wifi] joining '<ssid>'
[wifi] connected to '<ssid>': IP 192.168.x.x, RSSI -55 dBm
[wifi] phone page: http://aquarium.local or http://192.168.x.x
[clock] asking pool.ntp.org for the time
[clock] set: 2026-12-04 14:32:10 EST, 9 s after boot; clock record stored
```
| Symptom | Likely cause |
|---|---|
| `[store] LittleFS mount FAILED` | Board flashed with another partition layout: check the build used `partitions.csv`, flash with `--erase` |
| `[store] could not open the log folder` | Filesystem mounted but not writable: note it; `--erase` and try again |
| `[store] ... skipped N lines` | A power cut tore the last line (fine), or data from a newer firmware |
| `[wifi] '<ssid>': network not found (2.4 GHz only)` | 5 GHz-only network, typo, or out of range |
| `[wifi] '<ssid>': wrong password?` | Wrong password (or a router that's slow to answer: try again) |
| `[wifi] '<ssid>': could not connect (reason N)` | Note N (ESP-IDF `wifi_err_reason_t`) |
| Resets in a loop, `panic` | Note the backtrace; `[sys] UI built` missing = display/LVGL, missing `[store]` lines = storage |
| `A stack overflow in task data` / `loopTask`, or `Stack canary watchpoint triggered (...)` | That task's stack is too small: note which; raise it (`data`: `xTaskCreatePinnedToCore` in `api_local.cpp`; `loopTask`: `SET_LOOP_TASK_STACK_SIZE(16 * 1024);` in the `.ino`) |
| `reset: watchdog`, `task_wdt` in the log | Something on core 0 ran > 5 s without a break: note the last `[web]` / `[trend]` line before it |

**Screen** (no Wi-Fi needed): compare against the simulator
- [ ] Home starts empty ("No data", "Water change: none   Fed: none").
- [ ] Nav: Trends, Log and Settings open, Home returns.
- [ ] Settings: Storage shows `0 entries` and flash use close to the `[store] LittleFS`
      line; Device shows the uptime counting and today's build time.
- [ ] Log: pick NO3, +/- step and hold-to-repeat, hint colour changes at 20/40 ppm.
- [ ] Save reading: `Saving...` then `Saved`; serial shows `[store] reading nitrate_ppm=20: stored`.
      The Home tile shows it with `Manual - 0 s ago`, counting up.
- [ ] Trends, NO3: one dot at the right edge and `1 reading`; save a second value and
      it shows within a minute (or tap another metric and back). Switching metrics and
      ranges redraws within about a second.
- [ ] Water change 25%: `Saved: Water change 25%`; Home shows `Water change: 0 s ago`.
- [ ] Fed: `Saved: Feeding`; Home shows `Fed: 0 s ago`. Meds, Filter and Clean each say
      `Saved: ...`; serial shows e.g. `[store] care tank_clean=nan: stored` (nan: no
      amount). They appear in the phone page's recent list (step 5).
- [ ] Undo: save NO3 25, then tap **Undo** within 15 s: `Undone: Nitrate`; serial shows
      `[store] undo <seg>.<line>: stored`; the NO3 tile goes back to its value before
      (or `No data`). Undo disappears 15 s after a save and when you save again.

## 4. Wi-Fi with the setup hotspot
Without Wi-Fi in `config.h` the hotspot is already on. With it: Settings, **Forget
Wi-Fi**, tap again (serial: `[wifi] forgot '<ssid>'`); the hotspot comes on straight away,
and `config.h`'s network isn't used again (until an `--erase`).
- [ ] Header says **Setup** (amber); under the tiles: `Join Wi-Fi 'AquariumHQ' (pass:
      aquariumhq)` and `then open http://192.168.4.1`. Settings says `Setup hotspot on`
      with the same instructions, and its button is greyed out.
- [ ] Join `AquariumHQ` from the phone (it may warn "no internet": stay connected). The
      setup page opens by itself; if not, open `http://192.168.4.1`. Works on: ____
      (iPhone / Android / both).
- [ ] **Find networks** lists yours (serial: `[wifi] scan: N networks`).
- [ ] Wrong password first: within a few seconds the page says `Not connected: wrong
      password?` (serial: `[wifi] '<ssid>': wrong password?`); the hotspot stays on.
- [ ] Right password, your timezone, **Save and connect**: the page says `Connected` and
      shows the phone address; the header turns **Wi-Fi** (green) with the local time.
      Settings: `Connected to <ssid>`, the IP and signal (compare with step 2's RSSI).
- [ ] About 2 minutes later: `[wifi] setup hotspot off`, `AquariumHQ` disappears from the
      phone's list, the phone rejoins the home Wi-Fi by itself.
- [ ] Restart the board: it joins the saved network without the hotspot (the network
      saved here wins over `config.h`).
- [ ] Forget Wi-Fi: one tap turns the button red (`Tap again to forget Wi-Fi`) and it goes
      back by itself after 5 s; two taps bring the hotspot back within a couple of
      seconds, and a restart stays in setup. Join the network again from the phone.
      Settings after the forget shows `Setup hotspot on` with the join instructions and
      no `could not connect (reason 8)` line (that reason is the board's own disconnect).

| Symptom | Likely cause |
|---|---|
| Phone can't see `AquariumHQ` | Hotspot not on yet (wait a minute after a failed join); check the serial log |
| Setup page doesn't pop up | Some phones skip captive portals: open `http://192.168.4.1` |
| Page saves but never connects | The page and serial show why (not found = 5 GHz-only or out of range) |
| Phone keeps dropping off the hotspot | Note it: the board pauses home-network retries while a phone is on it |

## 5. Clock
- [ ] Within a minute of joining: `[clock] set: ...` with the right local time; the
      header shows it (12-hour).
- [ ] Time off by whole hours: pick the timezone again on `http://aquarium.local/setup`;
      the header updates straight away.
- [ ] No `[clock] set` after a few minutes: NTP (UDP port 123) blocked by the router or
      no internet. Everything else still works; ages count from uptime.

## 6. Phone (on the home network)
- [ ] `http://aquarium.local` opens (else the IP under the tiles; note which phones need
      the IP: ____). It shows the same values as the screen.
- [ ] Log a reading on the phone: `Saved`; the screen's tile updates within a second;
      serial shows `[web] POST /api/readings -> 201` (only POSTs and errors are logged).
- [ ] Log a water change and a feeding on the phone; the screen's "Water change" and
      "Fed" reset. The phone's "Last fed" matches the screen.
- [ ] Log one on the screen; the phone shows it after a refresh (or within 30 s).
- [ ] Remove it on the phone (the x in Recent, then OK): it leaves the list, and the
      screen's tile or "Fed" falls back to the entry before within a second; serial shows
      `[web] POST /api/void -> 201`.
- [ ] Typo check: enter pH 15 on the phone: the page refuses it (`Must be 0-14`), nothing
      stored.
- [ ] Recent list on the phone matches what you logged, newest first.
- [ ] Trends on the phone: same points, latest, low and high as the screen's Trends.
- [ ] **Download CSV**: opens in a spreadsheet with every entry, times in UTC
      (serial: `[web] CSV export sent`). The screen kept responding during the download.
- [ ] **Import a CSV** with that file: `Done: 0 added, N already here` (it's this
      board's own data). Serial: `[web] import ... in N ms` per 100-line piece: note
      the time ____ ms (LittleFS write speed). The screen stays responsive meanwhile.
- [ ] A bigger import: export the simulator's `ok` scenario
      (`curl -o big.csv localhost:8080/api/export.csv` with `AQUARIUM_SCENARIO=ok`
      running, ~860 rows) and import it on the phone. It finishes, no reset (serial: no
      new `[sys] Aquarium HQ starting`); the first piece is the slowest (it reads the
      whole log for duplicates): ____ ms.
- [ ] From a computer: `curl http://aquarium.local/api/status` shows the IP, RSSI and storage use.

## 7. Restarts, power cuts and offline
- [ ] **Offline**: turn the router off. Header **Offline** straight away; saving on the
      screen still works. After 5 minutes the setup hotspot comes on (header **Setup**).
      Router back on: **Wi-Fi** again within ~30 s, hotspot off 2 minutes later.
- [ ] **Restart** (RST): `loaded N records` matches what you logged (removed entries
      included); Home shows the same values with real ages, and removed entries stay removed.
- [ ] **Power cut while saving**: tap Save and pull the USB within a second, several
      times. Every boot still loads and saving still works; `skipped N lines` counts the
      lines torn by those cuts (at most one per cut, and it stays in the count).
- [ ] **Clock correction**: turn the router off, unplug and replug the board (a crash
      restart can keep the time; a power cut doesn't), so there's no `[clock] set`. Save a
      reading: it ages from uptime. Turn the router on and wait for `[clock] set ...
      clock record stored`, then restart: the reading keeps a real age, not `before restart`.
- [ ] **No clock, then restart**: router off, unplug/replug, save a reading, restart again
      with the router still off: that reading shows `before restart` (expected: it can't
      be dated). It gets a real age only if the clock is set in the boot it was saved in.

## 8. Soak
Leave it running overnight, with the phone page open part of the time.
- [ ] `[trend] ...` lines (once a minute while Trends is open): note the ms for the
      90-day view after a day of use ____ (reading the log; should stay well under 1 s).
- [ ] `[sys] status:` lines every 60 s: heap, `min` and LVGL numbers settle and stay flat
      (a steady drop = leak). Note them after 1 h ____ and next morning ____.
- [ ] Stack never used, by morning (after Trends, an import, a CSV download and a Wi-Fi
      scan have all run): loop ____ of 8192, `[sys] data task:` ____ of 12288. Under
      ~1500 bytes: raise that stack (see the step 3 symptoms table).
- [ ] No unexpected resets (`[sys] Aquarium HQ starting` appears only once).
- [ ] Wi-Fi stayed connected, or came back by itself after any router restart.
- [ ] Touch still responsive; screen not flickering; time still right.

## 8b. Temperature probe (once one is fitted)
A waterproof DS18B20 with a 4.7k resistor. Everything but the wiring and the driver was
tested in the simulator (`AQUARIUM_SCENARIO=probe` / `probemissing`, `AQUARIUM_PROBE=1`).
- [ ] Pick a GPIO on the board's expansion connector from the phone page's list (**Names and
      temperature probe**): it leaves out the ones the board uses itself. Pin ____.
- [ ] Wire it with the board **unplugged**: red to 3.3 V (not 5 V), black to GND, yellow to
      the pin, and the 4.7k between the pin and 3.3 V. Pick the pin on the phone page, **Save**.
- [ ] Serial: `[probe] found 28...... on GPIO n`. The page says
      `The probe is working.` If `no probe answers`: check the pin number and the resistor (without it the bus never answers).
- [ ] Home shows the live temperature with `Probe - live`; compare with an aquarium
      thermometer: ____ vs ____ (a DS18B20 is +-0.5 C, about +-0.9 F).
- [ ] About 15 s after boot: `[probe] reading 78.x F: stored`; the phone page's Recent
      list shows it as a sensor reading. Then no more than one every 15 minutes while
      steady; warm the probe in your hand: another within a minute or two.
- [ ] Pick **No probe**, save: Home goes back to the last stored temperature, without
      `Probe missing`. Pick the pin again: live within ~10 s. Both without a restart.
- [ ] Unplug the probe: within ~30 s `[probe] ... not answering`, Home says
      `Probe missing - last ... ago` in orange and the phone page warns. Plug it back:
      live again within ~10 s, no restart needed.
- [ ] Soak: no `[probe]` errors overnight, and Trends > Temp shows the night's curve.

## 9. Note the results
Open an issue for anything that differed (colour order, touch mapping, USB edge, flush time, RSSI,
which phones open the setup page and `aquarium.local`, memory numbers).
Leave out your Wi-Fi name and addresses.

## 10. Release check (every release)
Steps 0-9 are for a new board. After that, run the release check before tagging a release
and after any change to `net_local.cpp`, `api_local.cpp`, the `.ino`, `partitions.csv` or
the LVGL config (`lv_conf.board.h`):

1. Flash the commit (`firmware/tools/flash.sh aquarium_hq_screen`; never `--erase` for this).
2. `firmware/tools/board_smoke.sh --record --writes` (add the IP if `aquarium.local` doesn't
   resolve). It checks the API, the export and the phone page over Wi-Fi, saves and removes
   one reading and one care event, and writes `docs/test-runs/<date>-<commit>.md`.
3. Go through that file's checklist on the board (touch, fonts, Undo, Wi-Fi drop, clock,
   power cut, memory) and add notes. The file stays on your computer (gitignored): it holds
   your network and readings.

The checklist itself is `docs/test-runs/TEMPLATE.md`.

## 11. Updates over Wi-Fi (the first time)
Updates go to the spare app slot and the board restarts into them; the old firmware stays
until the new one has run a minute on the network. Keep the USB cable at hand the first
time: if anything goes wrong, `firmware/tools/flash.sh aquarium_hq_screen` (never
`--erase`) puts it right and keeps the readings.

1. Flash the current commit over USB as usual, so both slots start from a known state.
2. Change something you can see (e.g. a label in `ui.cpp`), run `firmware/tools/build.sh`
   (it ends with `check_bin: aquarium_hq_screen.ino.bin: ... installable over Wi-Fi, id ...`).
   Note the id's first 8 digits: ________.
3. Phone page, **Firmware update**: pick
   `firmware/.arduino/out/aquarium_hq_screen/aquarium_hq_screen.ino.bin`, **Update**. The
   screen shows `Updating firmware` with a percentage, then `Restarting`. Serial:
   `[ota] receiving ... bytes`, `[ota] firmware of ... bytes written and checked`, and after
   the restart `[ota] running new firmware from app1` and, a minute later,
   `[ota] new firmware kept`.
4. The page says `Updated: now running image <those 8 digits> (build of ...)`; serial after
   the restart: `[ota] running app1, build ..., id <the same>`; Settings shows the new build
   stamp; the change from step 2 is there; the readings are all still there. Send the same
   file again: `Installed again: the same image (...) is running.`
5. Refused files: pick `bringup_test.ino.bin` (`not Aquarium HQ firmware`), and any other
   file (`not a firmware file`). Nothing restarts.
6. Rollback (once): build a firmware that crashes at start (e.g. `abort();` as the first
   line of `setup()`), update to it. The board restarts, crashes, and comes back on the
   old firmware by itself; the page says `The device came back with the old firmware`.
   Serial shows the bootloader picking the old slot. Remove the `abort();`.
7. Unplug during an update (while the percentage runs): it starts again on the old firmware.
8. Cut the upload instead (turn the phone's Wi-Fi off while the percentage runs): within
   about a minute the screen leaves `Updating firmware` and works again, still on the old
   firmware. Serial: `[ota] upload cut off after ... bytes: nothing installed`.

## 12. microSD card (the first time)
With a card in, the log lives on it; flash keeps what it had as a fallback. Use a card
formatted FAT32 (32 GB or less) or exFAT on a computer. The slot's pins are `SD_CS`,
`SD_MOSI`, `SD_SCK`, `SD_MISO` in `config.h` (defaults 10, 11, 12, 13: the JC3248W535's
TF slot).

1. Board off, card in, power on. Serial: `[card] microSD SDHC/SDXC, ... MB`, then
   `[card] copied the log from flash onto the card (... ms)` and
   `[store] log in /sdcard/aquarium-hq`. `[card] no microSD card`: check the pins
   (and that the card reads on a computer). Copy time for ____ KB of log: ____ ms.
2. Settings: `microSD: ... MB used of ... MB`; Home and the phone page show the same
   readings as before; Log's Undo still works on an old entry.
3. Card missing: power off, take the card out, power on. Home shows `Card missing`
   (amber), the phone page says the card isn't in. Save a reading from the screen and one
   from the phone; both show.
4. Card back: power off, card in, power on. Serial: `[card] from flash, saved while the
   card was out: 2 added`. Both readings are there (as `Import` on the phone page).
5. Card out while running: saving shows `Storage error` until a restart, which then
   goes on as in step 3.
6. A card with something else on it (photos): only an `aquarium-hq` folder is added.
   An unreadable card (e.g. NTFS): `[card] no microSD card`, flash as before.

## 13. Web installer (before the first release, and after changing it)
The installer erases or overwrites the board: download the CSV first, or use a spare one.
Make the site in a fresh clone without `config.h` (`make_site.js`), serve the folder
(`npx http-server site -a 127.0.0.1`) and open it in Chrome on this computer.
- [ ] Install with **Erase device** ticked: it finishes, and the board starts in setup with the
      hotspot on and no readings.
- [ ] Join Wi-Fi, save a reading, install again with it **unticked**: the reading and the
      Wi-Fi are still there.
- [ ] Windows: the board shows up in the list without installing a driver.

**Starting over**: `firmware/tools/flash.sh --erase aquarium_hq_screen` deletes every
stored reading and the saved Wi-Fi network and timezone. Download the CSV first, then
after setup use **Import a CSV** on the phone page to put the readings back (they show
as `Import`; ones saved before a restart without a clock can't be restored). It doesn't
touch a microSD card: with the card in, the readings are still there after the erase.
