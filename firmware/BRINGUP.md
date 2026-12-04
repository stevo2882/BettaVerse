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
> **Interim:** until phase 2 (on-device storage) the app still looks for the old server,
> so the header shows **No server** and saves fail. That is expected. This step checks
> the screens, touch and Wi-Fi; phase 5 extends it for storage, the clock and the phone page.

```
firmware/tools/flash.sh aquarium_hq_screen
```
**Boot log**: expect, in order
```
[sys] Aquarium HQ starting (reset: ...)
[sys] UI built: heap ... LVGL ~35/64 KB ...
[net] Wi-Fi '<ssid>', ...
[wifi] connected: IP 192.168.x.x, RSSI -55 dBm, channel 6
[net] GET /summary -> error ...        (expected for now: no server)
```
| Symptom | Likely cause |
|---|---|
| `[wifi] not connected (SSID not found ...)` | 5 GHz-only network, typo, or out of range |
| `[wifi] not connected (connect failed ...)` | Wrong password |

**Screens**: compare against the simulator (`firmware/simulator`, scenario `noserver`)
- [ ] Home layout matches the simulator; header says **No server** once Wi-Fi connects.
- [ ] Nav: Log opens, back arrow returns. (Trends/Settings do nothing yet; expected.)
- [ ] Log: pick NO3, +/- step and hold-to-repeat, hint colour changes at 20/40 ppm.
- [ ] Save reading: `Saving...` then `Couldn't save - check server` (expected for now).
- [ ] Turn off Wi-Fi (or the router) briefly: **No Wi-Fi**, then it reconnects by itself.

**Soak**: leave it running an hour or more.
- [ ] `[sys] status:` lines every 60 s: heap and LVGL numbers stay flat (a steady
      drop = leak). No unexpected resets.
- [ ] Touch still responsive; screen not flickering.

## 4. Record the results
Note anything that differed (colour order, touch mapping, USB edge, flush time, RSSI)
in an issue or PR, then update `firmware/README.md` "Verified" with what was checked
on the real board.
