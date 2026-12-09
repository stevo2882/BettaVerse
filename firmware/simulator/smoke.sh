#!/usr/bin/env bash
# Smoke test for the simulator (CI runs it under xvfb-run; on a Mac it runs as is):
#   1. screenshots every scenario, plus the Trends, Log and Settings screens, a tap on "Fed"
#      (and on Undo after it) and the armed "Forget Wi-Fi" button, into OUT_DIR as PNGs, and
#      compares each with its golden image in goldens/, pixel for pixel. A changed pixel, a
#      crash, a missing golden or a tap that finds no button fails it; a changed frame leaves
#      NAME-diff.png (changed pixels red) next to NAME.png.
#   2. starts the phone server and checks the page, a POST and the summary.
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
fails=0
limit=""; command -v timeout >/dev/null && limit="timeout 30"   # a hung run fails, not hangs

# Fixed clock for every frame: Thu 1 Jan 2026 16:00 UTC (11:00 AM in the simulator's
# default timezone, US Eastern), and a fixed boot id.
NOW=1767283200
shots=" "   # names rendered, to spot goldens nothing renders any more

render() {   # file, golden ("" = don't compare), then VAR=value settings
  local f="$1" g="$2"; shift 2
  env AQUARIUM_NOW=$NOW AQUARIUM_BOOT_ID=7 "$@" AQUARIUM_GOLDEN="$g" AQUARIUM_SCREENSHOT="$f" \
    $limit "$sim" >/dev/null 2>"$f.err"
}

shot() {   # name, then VAR=value settings
  local name="$1"; shift
  local f="$out/$name.png" g="$goldens/$name.png" rc=0
  shots="$shots$name "
  rm -f "$f" "$out/$name-diff.png"
  if [ -n "$update" ]; then
    render "$f" "" "$@" || rc=$?
    if [ $rc -ne 0 ]; then echo "FAIL  $name: $(head -1 "$f.err")"; fails=$((fails + 1)); return; fi
    render "$f.again.png" "" "$@" || rc=$?
    if [ $rc -ne 0 ] || ! cmp -s "$f" "$f.again.png"; then
      echo "FAIL  $name doesn't repeat (golden not written)"; fails=$((fails + 1)); return
    fi
    rm -f "$f.again.png" "$f.again.png.err" "$f.err"
    if cmp -s "$f" "$g"; then echo "same  $name"
    else cp "$f" "$g"; echo "wrote $name"; fi
    return
  fi
  render "$f" "$g" "$@" || rc=$?
  case $rc in
    0) rm -f "$f.err"; echo "ok    $name" ;;
    3) echo "FAIL  $name: $(head -1 "$f.err")"; fails=$((fails + 1)) ;;
    4) echo "FAIL  $name: no golden (run UPDATE_GOLDENS=1 $0 and review it)"; fails=$((fails + 1)) ;;
    *) echo "FAIL  $name: $(head -1 "$f.err")"; fails=$((fails + 1)) ;;
  esac
}

for s in ok warning alert empty offline storagefail noclock setup; do
  shot "home_$s" AQUARIUM_SCENARIO=$s
done
shot log_ok          AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log
shot log_fed         AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="Fed"
# Fed, two steps while the save finishes and Undo appears (the UI checks once a second), then Undo
shot log_undone      AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="Fed;wait;wait;Undo"
shot trends_ok       AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends
shot trends_temp_90d AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends AQUARIUM_TAPS="Temp;90 days"
shot trends_warning  AQUARIUM_SCENARIO=warning AQUARIUM_SCREEN=trends AQUARIUM_TAPS="NO3"
shot trends_empty    AQUARIUM_SCENARIO=empty AQUARIUM_SCREEN=trends
shot settings_ok     AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings
shot settings_setup  AQUARIUM_SCENARIO=setup AQUARIUM_SCREEN=settings
shot settings_armed  AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_TAPS="Forget Wi-Fi and start setup"

# Goldens that no shot renders any more (renamed or removed screens).
for g in "$goldens"/*.png; do
  [ -e "$g" ] || continue
  n="$(basename "$g" .png)"
  case "$shots" in *" $n "*) ;; *)
    if [ -n "$update" ]; then rm -f "$g"; echo "removed golden $n (no shot renders it)"
    else echo "FAIL  golden $n: no shot renders it (UPDATE_GOLDENS=1 removes it)"; fails=$((fails + 1)); fi ;;
  esac
done
if [ -n "$update" ]; then
  echo "goldens updated in $goldens: review the changed PNGs before committing"
fi

# Phone server on a spare port with an empty data folder.
port=18080
data="$(mktemp -d)"
AQUARIUM_DATA="$data" AQUARIUM_HTTP_PORT=$port "$sim" >"$out/http.log" 2>&1 &
pid=$!
trap 'kill $pid 2>/dev/null || true; rm -rf "$data"' EXIT
up=0
for _ in $(seq 50); do
  curl -sf "localhost:$port/api/summary" >/dev/null && { up=1; break; }
  sleep 0.2
done
check() {   # description, command
  if eval "$2" >/dev/null 2>&1; then echo "ok    $1"; else echo "FAIL  $1"; fails=$((fails + 1)); fi
}
# The newest pH reading's id, removed with POST /api/void: the summary then has no pH.
void_check() {
  local id
  id=$(curl -sf "localhost:$port/api/readings?metric=ph&limit=1" | sed -n 's/.*"id":"\([0-9.]*\)".*/\1/p')
  [ -n "$id" ] &&
    curl -sf -X POST "localhost:$port/api/void" -d "{\"id\":\"$id\"}" | grep -q '"duplicate":false' &&
    ! curl -sf "localhost:$port/api/summary" | grep -q '"ph"'
}
if [ $up = 1 ]; then
  check "GET / is the phone page" "curl -sf localhost:$port/ | grep -q 'Log a reading'"
  check "POST /api/readings stores" \
    "curl -sf -X POST localhost:$port/api/readings -d '{\"metric\":\"ph\",\"value\":7.2,\"client_ref\":\"smoke1\"}' | grep -q '\"ok\":true'"
  check "GET /api/summary shows it" "curl -sf localhost:$port/api/summary | grep -q '7.2'"
  check "POST /api/care-events feeding shows as last fed" \
    "curl -sf -X POST localhost:$port/api/care-events -d '{\"event_type\":\"feeding\",\"client_ref\":\"smoke2\"}' | grep -q '\"ok\":true' &&
     curl -sf localhost:$port/api/summary | grep -q '\"last_feeding_logged\":true'"
  check "POST /api/void removes it" void_check
  check "POST /api/readings stores again" \
    "curl -sf -X POST localhost:$port/api/readings -d '{\"metric\":\"ph\",\"value\":7.2,\"client_ref\":\"smoke3\"}' | grep -q '\"ok\":true'"
  check "GET /api/trend shows it" "curl -sf 'localhost:$port/api/trend?metric=ph&days=7' | grep -q '\"readings\":1'"
  check "POST /api/import: own export is all duplicates" \
    "curl -sf localhost:$port/api/export.csv | curl -sf -X POST -H 'Content-Type: text/csv' --data-binary @- localhost:$port/api/import | grep -q '\"stored\":0,\"duplicates\":2,'"
  check "POST /api/import stores a new row" \
    "printf 'type,metric_or_event,value,epoch\\nreading,nitrate_ppm,15,1733011200\\n' | curl -sf -X POST -H 'Content-Type: text/csv' --data-binary @- localhost:$port/api/import | grep -q '\"stored\":1,'"
  check "pH 15 is refused (400)" \
    "[ \"\$(curl -s -o /dev/null -w '%{http_code}' -X POST localhost:$port/api/readings -d '{\"metric\":\"ph\",\"value\":15}')\" = 400 ]"
else
  echo "FAIL  phone server never answered on port $port (log: $out/http.log)"; fails=$((fails + 1))
fi

if [ $fails -gt 0 ]; then echo "$fails failed"; exit 1; fi
echo "simulator smoke test passed; screenshots in $out"
