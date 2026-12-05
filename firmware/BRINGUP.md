# Day-one bring-up checklist (Guition JC3248W535)

Work top to bottom. Each step checks one layer, so when something fails you know
which layer it is. Commands run from the repo root on the Mac.

## 0. Before the board arrives
- [ ] `brew install arduino-cli` and run `firmware/tools/build.sh` once (installs the
      pinned toolchain, ~5 GB, and proves both sketches compile).
- [ ] Copy `firmware/aquarium_hq_screen/config.example.h` to `config.h` and set
      `WIFI_SSID` / `WIFI_PASS`: a **2.4 GHz** network (the ESP32-S3 can't see 5 GHz).
- [ ] A USB-C cable that carries **data** (many charge-only cables don't).

## 1. Power and USB
- [ ] Plug in. The factory demo (if any) shows: backlight, panel and power are alive.
- [ ] A port appears: `ls /dev/cu.usbmodem*`. None? Try another cable/port.

## 2. Hardware test sketch
```
firmware/tools/flash.sh bringup_test
```
If upload can't connect: hold **BOOT**, tap **RST**, release **BOOT**, run it again.
After uploading, tap **RST** once if the serial monitor stays blank.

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
- [ ] Which edge is the USB port on? (decides how the board gets mounted)
- [ ] `Full-frame flush:` time: ____ ms. Under ~50 ms is fine for this UI.

**Wi-Fi scan**: your network listed? RSSI: ____ dBm (better than -70 is comfortable).

**Touch**: tap the screen, then tap each of the 5 targets.
- [ ] `Touch: PASS` (all within 15 px). Worst error: ____ px.
      Failing with a consistent offset, swapped x/y or mirrored axis = touch mapping;
      the serial log has each tap's coordinates to work out the fix.
- [ ] Free-draw: lines follow your finger with no gaps or ghost touches.

## 3. The app
> Phase 5 brings this checklist fully up to date.

```
firmware/tools/flash.sh aquarium_hq_screen
```
**Boot log**: expect, in order
```
[sys] Aquarium HQ starting (reset: ...)
[sys] UI built: heap ... LVGL ~35/64 KB ...
[store] LittleFS: 8 KB used of ~10000 KB        (first boot formats it; takes a few seconds)
[store] loaded 0 records from 0 segments (0 KB)
[wifi] joining '<ssid>'                        (or: no home network set + setup hotspot on)
[wifi] connected to '<ssid>': IP 192.168.x.x, RSSI -55 dBm
[wifi] phone page: http://aquarium.local or http://192.168.x.x
[clock] asking pool.ntp.org for the time
[clock] set: 2026-12-04 14:32:10 EST, 9 s after boot; clock record stored
```
| Symptom | Likely cause |
|---|---|
| `[store] LittleFS mount FAILED` | Board flashed with another partition layout: check the build used `partitions.csv` |
| `[store] ... skipped N lines` | A power cut tore the last line (fine), or data from a newer firmware |
| `[wifi] SSID not found ...` | 5 GHz-only network, typo, or out of range (Wi-Fi is optional) |
| `[wifi] connect failed ...` | Wrong password |
| No `[clock] set` a minute after Wi-Fi connects | NTP blocked by the router/network (UDP port 123), or no internet |
| Time on screen off by whole hours | Timezone: pick it on the setup page (`http://aquarium.local/setup`) |
| `aquarium.local` doesn't open | Some Android phones and routers don't do mDNS: use the IP on the screen |

**Screens**: compare against the simulator (`firmware/simulator`)
- [ ] Home starts empty ("No data"); header says **Wi-Fi** (or **Offline** without it).
- [ ] Once `[clock] set` appears, the header shows the right local time (12-hour).
- [ ] Nav: Log opens, back arrow returns. (Trends/Settings do nothing yet; expected.)
- [ ] Log: pick NO3, +/- step and hold-to-repeat, hint colour changes at 20/40 ppm.
- [ ] Save reading: `Saving...` then `Saved`; serial shows `[store] reading nitrate_ppm=20: stored`.
      The Home tile shows it with `Manual - 0 s ago`, counting up.
- [ ] Water change 25%: `Saved`; Home shows `Last water change: 0 s ago`.
- [ ] Turn Wi-Fi off (or unplug the router): header **Offline**, saving still works.
- [ ] **Restart** (RST or unplug): the boot log says `loaded N records`, and Home shows the
      same values with real ages (if the clock was set before the restart).
- [ ] **Clock correction**: turn the router off, unplug and replug the board (a crash
      restart can keep the time; a power cut doesn't), so there's no `[clock] set`. Save a
      reading: it ages from uptime. Turn the router on and wait for `[clock] set ...
      clock record stored`, then restart: the reading keeps a real age, not `before restart`.

**Phone** (on the home network; compare with the simulator's page at `localhost:8080`)
- [ ] `http://aquarium.local` (or the IP) shows the same values as the screen.
- [ ] Log a reading on the phone: `Saved`; the screen's tile updates within a second.
- [ ] Log a water change on the phone; the screen's "Last water change" resets.
- [ ] Download CSV: opens in a spreadsheet with every entry so far.
- [ ] While the CSV downloads, the screen keeps responding.

**Setup hotspot**
- [ ] Forget the network: power up with the router off. After about a minute the header
      says **Setup** and the screen shows `Join Wi-Fi 'AquariumHQ' ...`.
- [ ] Join `AquariumHQ` from a phone: the setup page opens by itself (or open
      `http://192.168.4.1`). Find networks lists yours.
- [ ] Turn the router on, save your network: the page says `Connected`, the screen shows
      the phone address, and about 2 minutes later the hotspot disappears.
- [ ] Wrong password: the page says not connected; the hotspot stays on to try again.

**Soak**: leave it running an hour or more.
- [ ] `[sys] status:` lines every 60 s: heap and LVGL numbers stay flat (a steady
      drop = leak). No unexpected resets.
- [ ] Touch still responsive; screen not flickering.

## 4. Record the results
Note anything that differed (colour order, touch mapping, USB edge, flush time, RSSI)
in an issue or PR, then update `firmware/README.md` "Verified" with what was checked
on the real board.
