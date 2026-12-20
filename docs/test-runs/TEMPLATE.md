# Board test runs

One file per run on the real board: `firmware/tools/board_smoke.sh --record --writes` writes
`<date>-<commit>.md` here with the smoke test's output and the checklist below. Tick it on
the board and add notes (numbers, anything odd). The files are gitignored: they hold your
network and readings. When and why to run it:
`firmware/BRINGUP.md`, "Release check". The checklist below is the one source; the recorded
files copy it.

## Release checklist
Flash the commit being released (`firmware/tools/flash.sh aquarium_hq_screen`, never
`--erase`), keep the serial monitor open, then:

- [ ] Smoke test passed (above), with `--writes`.
- [ ] Touch: all four corners and the centre hit what's under the finger (Log steppers,
      Trends chips, Settings rows).
- [ ] Fonts: degree sign, arrows and icons draw; no empty boxes on any screen.
- [ ] Log a reading on the screen: it shows on the phone page within a few seconds.
      Undo appears, and removes it (phone page and screen agree).
- [ ] Log a reading on the phone: it shows on the screen; the status colour is right.
- [ ] Trends: 7 and 90 days draw; note `[trend]` ms for 90 days ____ (under 1 s).
- [ ] Wi-Fi drop: turn the router (or its Wi-Fi) off for a minute, then on. The screen
      shows the problem, then reconnects by itself; the phone page works again.
- [ ] Clock: after a restart, the time is right within a minute (NTP), in `TIMEZONE`.
- [ ] Power cut during a save: tap Save and pull USB at once, three times. After each boot
      the log loads (`[store]` line, no error) and nothing older is missing.
- [ ] Setup hotspot (only if `net_local.cpp` or the pages changed): Settings, **Forget
      Wi-Fi**, tap again; join `AquariumHQ` from a phone and set Wi-Fi again (BRINGUP step 4).
      It comes back on the home network with the readings intact.
- [ ] Device password: set one on the phone page; a second phone (or private tab) is asked
      for it on Save; restart the board: still set, the first phone still saves. Settings on
      the screen: **Remove**, tap again; phones save without it.
- [ ] microSD card (if one is in): Settings shows `microSD: ... MB used`; serial `[store] log in
      /sdcard/aquarium-hq`. (First card, card missing, card back: BRINGUP section 12.)
- [ ] Update over Wi-Fi: send this build's `aquarium_hq_screen.ino.bin` from the phone page;
      `Updating firmware`, restart, the page shows the new build, `[ota] new firmware kept`
      after a minute. (First time: all of BRINGUP section 11.)
- [ ] Temperature probe (if fitted): Home shows `Probe - live`; unplug it: `Probe missing`
      within ~30 s; plug it back: live again within ~10 s.
- [ ] `[sys] status:` after 30 min: heap ____ min ____ (flat, not dropping).
- [ ] No unexpected resets (`[sys] Aquarium HQ starting` once per boot you caused).

## Notes
