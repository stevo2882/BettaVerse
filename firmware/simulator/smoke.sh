#!/usr/bin/env bash
# Smoke test for the simulator (CI runs it under xvfb-run; on a Mac it runs as is):
#   1. screenshots every scenario, plus the Trends, Log and Settings screens, a tap on "Fed"
#      (and on Undo after it) and the armed "Forget Wi-Fi" button, into OUT_DIR as PNGs, and
#      compares each with its golden image in goldens/, pixel for pixel. A changed pixel, a
#      crash, a missing golden or a tap that finds no button fails it; a changed frame leaves
#      NAME-diff.png (changed pixels red) next to NAME.png.
#   2. starts the phone server on a free port and checks it serves the phone page (its own
#      server: a busy port, e.g. another smoke run's, is skipped, never borrowed). The API
#      itself is tested route by route in firmware/e2e (cd firmware/e2e && npm ci && npm test).
# Every line also goes to OUT_DIR/smoke.log; a failing shot keeps NAME.png.err (the
# simulator's stderr) and a failing server check keeps its http log, both named in the FAIL line.
# After an intended UI change: UPDATE_GOLDENS=1 firmware/simulator/smoke.sh renders each frame
# twice, refuses one that doesn't repeat, and rewrites goldens/ (review the PNGs in the diff).
# Frames are the same on macOS and Linux (fixed clock and boot id, virtual time: main.cpp).
# Usage: firmware/simulator/smoke.sh [OUT_DIR]   (after building the simulator)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
sim="$here/build/aquarium_sim"
out="${1:-$here/build/smoke}"
goldens="$here/goldens"
update="${UPDATE_GOLDENS:-}"
[ -x "$sim" ] || { echo "build the simulator first: $sim not found"; exit 1; }
mkdir -p "$out" "$goldens"
log="$out/smoke.log"
: >"$log"
say() { echo "$*"; echo "$*" >>"$log"; }
say "smoke $(date -u +%Y-%m-%dT%H:%M:%SZ) on $(uname -sm), $(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo '?')${update:+ (UPDATE_GOLDENS)}"
fails=0
fail() { say "FAIL  $*"; fails=$((fails + 1)); }
limit=""; command -v timeout >/dev/null && limit="timeout 30"   # a hung run fails, not hangs

# Fixed clock for every frame: Thu 1 Jan 2026 16:00 UTC (11:00 AM in the simulator's
# default timezone, US Eastern), and a fixed boot id.
NOW=1767283200
shots=" "   # names rendered, to spot goldens nothing renders any more
peak=0; peak_shot=""; no_peak=""   # the most LVGL memory a shot used, for the check below

render() {   # file, golden ("" = don't compare), then VAR=value settings
  local f="$1" g="$2" rc=0 mem; shift 2
  env AQUARIUM_NOW=$NOW AQUARIUM_BOOT_ID=7 "$@" AQUARIUM_GOLDEN="$g" AQUARIUM_SCREENSHOT="$f" \
    $limit "$sim" >"$f.out" 2>"$f.err" || rc=$?
  mem="$(sed -n 's/^\[sim\] LVGL memory: peak \([0-9]*\) bytes$/\1/p' "$f.out")"
  rm -f "$f.out"
  if [ -z "$mem" ]; then no_peak="$(basename "$f" .png)"
  elif [ "$mem" -gt $peak ]; then peak=$mem; peak_shot="$(basename "$f" .png)"; fi
  return $rc
}

why() {   # file, exit code: the reason a render failed, and where its stderr is kept
  local f="$1" rc="$2" first
  first="$(head -1 "$f.err" 2>/dev/null || true)"
  case $rc in
    124) first="timed out after 30 s${first:+; $first}" ;;
    2) first="${first:-a tap found no button}" ;;
  esac
  echo "${first:-no message} (exit $rc; stderr: $f.err)"
}

shot() {   # name, then VAR=value settings
  local name="$1"; shift
  local f="$out/$name.png" g="$goldens/$name.png" rc=0
  shots="$shots$name "
  rm -f "$f" "$f.err" "$out/$name-diff.png" "$f.again.png" "$f.again.png.err"
  if [ -n "$update" ]; then
    render "$f" "" "$@" || rc=$?
    if [ $rc -ne 0 ]; then fail "$name: $(why "$f" $rc)"; return; fi
    render "$f.again.png" "" "$@" || rc=$?
    if [ $rc -ne 0 ]; then fail "$name (second render): $(why "$f.again.png" $rc)"; return; fi
    if ! cmp -s "$f" "$f.again.png"; then
      fail "$name doesn't repeat (golden not written; compare $f and $f.again.png)"; return
    fi
    rm -f "$f.again.png" "$f.again.png.err" "$f.err"
    if cmp -s "$f" "$g"; then say "same  $name"
    else cp "$f" "$g"; say "wrote $name"; fi
    return
  fi
  render "$f" "$g" "$@" || rc=$?
  case $rc in
    0) rm -f "$f.err"; say "ok    $name" ;;
    4) fail "$name: no golden (run UPDATE_GOLDENS=1 $0 and review it)" ;;
    *) fail "$name: $(why "$f" $rc)" ;;
  esac
}

# regression: the firmware update overlay covered every screen when the simulator left
# Snapshot.updating unset and the UI didn't zero its Snapshot: every golden here catches it.
for s in ok warning alert empty offline storagefail noclock setup probe probemissing updating card cardmissing; do
  shot "home_$s" AQUARIUM_SCENARIO=$s
done
# regression: the temperature tile kept "Manual - ... ago" and its bar after its
# readings were removed (as on the phone): shown first, then removed, it should look like
# no temperature at all.
shot home_temp_removed AQUARIUM_SCENARIO=ok AQUARIUM_TAPS="wait;wait;wait;wait;remove:temperature_f;wait;wait;wait;wait"
# The fish buddy: a face per mood (buddy.h), the night one at 10 PM, and a tap on the fish
# for its next line.
shot buddy_ok        AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=buddy
shot buddy_warning   AQUARIUM_SCENARIO=warning AQUARIUM_SCREEN=buddy
shot buddy_alert     AQUARIUM_SCENARIO=alert AQUARIUM_SCREEN=buddy
shot buddy_empty     AQUARIUM_SCENARIO=empty AQUARIUM_SCREEN=buddy AQUARIUM_FISH_NAME=Finn
shot home_long_name  AQUARIUM_SCENARIO=offline AQUARIUM_TANK_NAME="Grandma's big window tank"
shot buddy_long_name AQUARIUM_SCENARIO=warning AQUARIUM_SCREEN=buddy AQUARIUM_FISH_NAME="Commodore Wigglo"
shot buddy_night     AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=buddy AQUARIUM_NOW=$((NOW + 11 * 3600))
shot buddy_next      AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=buddy AQUARIUM_TAPS="wait;wait;wait;wait;160,300"
# Kid mode: only the fish until the PIN (1234 here) is entered; a wrong one; unlocked, the
# Settings buttons; choosing a PIN locks it.
shot kid_locked      AQUARIUM_SCENARIO=ok AQUARIUM_KID_PIN=1234
shot kid_pin         AQUARIUM_SCENARIO=ok AQUARIUM_KID_PIN=1234 AQUARIUM_TAPS="wait;wait;wait;wait;26,26;1;2"
shot kid_wrong_pin   AQUARIUM_SCENARIO=ok AQUARIUM_KID_PIN=1234 AQUARIUM_TAPS="wait;wait;wait;wait;26,26;1;1;1;1"
shot kid_unlocked_settings AQUARIUM_SCENARIO=ok AQUARIUM_KID_PIN=1234 \
  AQUARIUM_TAPS="wait;wait;wait;wait;26,26;1;2;3;4;Settings"
shot kid_set         AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_TAPS="wait;wait;wait;wait;Kid mode;5;6;7;8;5;6;7;8"
shot kid_mismatch    AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_TAPS="wait;wait;wait;wait;Kid mode;5;6;7;8;1;2;3;4"
shot log_ok          AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log
shot log_fed         AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="Fed"
# Fed, two steps while the save finishes and Undo appears (the UI checks once a second), then Undo
shot log_undone      AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="Fed;wait;wait;Undo"
shot trends_ok       AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends
shot trends_temp_90d AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends AQUARIUM_TAPS="Temp;90 days"
shot trends_warning  AQUARIUM_SCENARIO=warning AQUARIUM_SCREEN=trends AQUARIUM_TAPS="NO3"
shot trends_empty    AQUARIUM_SCENARIO=empty AQUARIUM_SCREEN=trends
# regression: with the answer late, as on a board with a long log, coming back to
# Trends after a save drew the previous answer ("Latest 7.0, 2 h ago"), not the new one.
# Trends, Log (nav at 200,455), save pH, back (30,26), Trends (120,455).
# regression: ammonia is OK only at 0 ppm, so its OK band had no height: 0 ppm
# readings (ok) sat on an all-warning chart, on the bottom edge over the "0.00 ppm" label.
shot trends_ammonia AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends AQUARIUM_TAPS="wait;NH3;wait;wait"
shot trends_after_save AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends AQUARIUM_TREND_DELAY_MS=200 \
  AQUARIUM_TAPS="wait;wait;200,455;pH;Save reading;wait;wait;wait;30,26;wait;120,455;wait;wait;wait;wait;wait;wait"
shot settings_ok     AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings
shot settings_setup  AQUARIUM_SCENARIO=setup AQUARIUM_SCREEN=settings
shot settings_card   AQUARIUM_SCENARIO=card AQUARIUM_SCREEN=settings
shot settings_cardmissing AQUARIUM_SCENARIO=cardmissing AQUARIUM_SCREEN=settings
shot settings_armed  AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_TAPS="Forget Wi-Fi and start setup"
shot settings_password_armed AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_PASSWORD=fishfood42 AQUARIUM_TAPS="Remove"
shot settings_password_removed AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_PASSWORD=fishfood42 \
  AQUARIUM_TAPS="Remove;Tap again;wait"

# regression: the fish buddy and kid mode nearly filled LVGL's 64 KB on the board, where LVGL
# halts when it runs out. The simulator's pointers are 64-bit, so its peaks are above the
# board's (78 KB for 54 KB); a quarter of the pool is kept for fragmentation.
pool_kb="$(sed -n 's/^#define LV_MEM_SIZE (\([0-9]*\) \* 1024U)$/\1/p' "$here/../lv_conf.board.h")"
pool_kb="${pool_kb:-64}"   # LVGL's default
if [ -n "$no_peak" ] || [ $peak = 0 ]; then fail "lvgl_memory: no peak reported by ${no_peak:-any shot}"
elif [ $peak -gt $((pool_kb * 1024 * 3 / 4)) ]; then
  fail "lvgl_memory: $peak_shot peaks at $((peak / 1024)) KB, over 3/4 of the board's $pool_kb KB (LV_MEM_SIZE in lv_conf.board.h)"
else say "ok    lvgl_memory: peak $((peak / 1024)) KB ($peak_shot) of the board's $pool_kb KB"; fi

# Goldens that no shot renders any more (renamed or removed screens).
for g in "$goldens"/*.png; do
  [ -e "$g" ] || continue
  n="$(basename "$g" .png)"
  case "$shots" in *" $n "*) ;; *)
    if [ -n "$update" ]; then rm -f "$g"; say "removed golden $n (no shot renders it)"
    else fail "golden $n: no shot renders it (UPDATE_GOLDENS=1 removes it)"; fi ;;
  esac
done
if [ -n "$update" ]; then
  say "goldens updated in $goldens: review the changed PNGs before committing"
fi

# Phone server with an empty data folder, on a free port. The port is only ours once the
# simulator's log says it serves there: a port another program (or another smoke run, e.g.
# from a second checkout) holds makes it log "could not serve", and then we try another one.
# A fixed port used to fail here when two runs overlapped: the second simulator couldn't bind,
# its checks reached the first run's server, and failed once that run stopped it.
pids=""
datas=""
cleanup() {
  local p
  for p in $pids; do kill "$p" 2>/dev/null || true; done
  for p in $pids; do wait "$p" 2>/dev/null || true; done
  [ -z "$datas" ] || rm -rf $datas
}
trap cleanup EXIT

start_sim() {   # port, log, then VAR=value settings; sets sim_pid, and serving=1 once it serves
  local port="$1" plog="$2" data i; shift 2
  data="$(mktemp -d)"
  datas="$datas $data"
  env "$@" AQUARIUM_DATA="$data" AQUARIUM_HTTP_PORT="$port" "$sim" >"$plog" 2>&1 &
  sim_pid=$!
  pids="$pids $sim_pid"
  serving=0
  for i in $(seq 100); do   # 20 s: it usually serves within half a second
    if grep -q "phone page: http://localhost:$port\$" "$plog"; then serving=1; return; fi
    grep -q "could not serve" "$plog" && break
    kill -0 "$sim_pid" 2>/dev/null || break
    sleep 0.2
  done
  kill "$sim_pid" 2>/dev/null || true
  wait "$sim_pid" 2>/dev/null || true
}

phone_check() {   # name, first port: starts a simulator on its own port, checks the phone page
  local name="$1" port="$2" plog="$out/$1.http.log" tries=0 alog="$out/$1.http.log.attempts"
  : >"$alog"
  while :; do
    tries=$((tries + 1))
    start_sim "$port" "$plog"
    { echo "== port $port (try $tries): serving=$serving"; cat "$plog"; } >>"$alog"
    [ $serving = 1 ] && break
    if [ $tries -ge 10 ] || ! grep -q "could not serve" "$plog"; then
      fail "$name: phone server didn't start (last try port $port; logs: $alog)"; return
    fi
    port=$((20000 + RANDOM % 20000))
  done
  local page=""
  page="$(curl -sf --max-time 10 "localhost:$port/api/summary" >/dev/null &&
          curl -sf --max-time 10 "localhost:$port/" || true)"
  case "$page" in
    *'Log a reading'*) say "ok    $name: serves the phone page on port $port (API tests: firmware/e2e)"
                       [ $tries -gt 1 ] || rm -f "$alog" ;;
    *) fail "$name: no phone page from its server on port $port (logs: $plog, $alog)" ;;
  esac
}

phone_check phone_server $((20000 + RANDOM % 20000))

# regression: a busy phone-server port made the check use (and lose) another run's server.
# Hold a port with a second simulator; the check must still start and use its own server.
blocker_port=0
for _ in 1 2 3 4 5; do
  p=$((20000 + RANDOM % 20000))
  start_sim "$p" "$out/phone_blocker.http.log"
  if [ $serving = 1 ]; then blocker_port=$p; break; fi
done
if [ $blocker_port = 0 ]; then
  fail "phone_busy_port: couldn't start the simulator that holds a port (log: $out/phone_blocker.http.log)"
else
  before=$fails
  phone_check phone_busy_port $blocker_port
  b="$out/phone_busy_port.http.log"
  if [ $fails = $before ] && ! grep -q "could not serve on port $blocker_port" "$b.attempts" 2>/dev/null; then
    fail "phone_busy_port: never tried the busy port $blocker_port (logs: $b, $b.attempts)"
  elif [ $fails = $before ] && ! grep -q "phone page: http://localhost:" "$b"; then
    fail "phone_busy_port: its own simulator never served (log: $b)"
  fi
fi

if [ $fails -gt 0 ]; then say "$fails failed (full output: $log)"; exit 1; fi
say "simulator smoke test passed; screenshots in $out"
