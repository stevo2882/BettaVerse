#!/usr/bin/env bash
# Smoke test for the simulator (CI runs it under xvfb-run; on a Mac it runs as is):
#   1. screenshots every scenario, plus the Trends, Log and Settings screens, a tap on "Fed"
#      (and on Undo after it) and the armed "Forget Wi-Fi" button, into OUT_DIR. A crash or a missing frame fails it.
#   2. starts the phone server and checks the page, a POST and the summary.
# Usage: firmware/simulator/smoke.sh [OUT_DIR]   (after building the simulator)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
sim="$here/build/aquarium_sim"
out="${1:-$here/build/smoke}"
[ -x "$sim" ] || { echo "build the simulator first: $sim not found"; exit 1; }
mkdir -p "$out"
fails=0
limit=""; command -v timeout >/dev/null && limit="timeout 30"   # a hung run fails, not hangs

# BMP of 320x480 at 32 bits: 54-byte header + 614400 bytes of pixels.
shot() {   # name, then VAR=value settings
  local name="$1"; shift
  local f="$out/$name.bmp"
  rm -f "$f"
  if env "$@" AQUARIUM_SCREENSHOT="$f" $limit "$sim" >/dev/null && [ -f "$f" ] &&
     [ "$(wc -c < "$f" | tr -d ' ')" -eq 614454 ]; then
    echo "ok    $name"
  else
    echo "FAIL  $name"; fails=$((fails + 1))
  fi
}

for s in ok warning alert empty offline storagefail noclock setup; do
  shot "home_$s" AQUARIUM_SCENARIO=$s
done
shot log_ok          AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log
shot log_fed         AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log AQUARIUM_TAPS="43,356"
# Fed, five taps on a blank spot while the save finishes and Undo shows, then Undo
shot log_undone      AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=log \
  AQUARIUM_TAPS="43,356;160,133;160,133;160,133;160,133;160,133;270,400"
shot trends_ok       AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends
shot trends_temp_90d AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=trends AQUARIUM_TAPS="36,58;264,394"
shot trends_warning  AQUARIUM_SCENARIO=warning AQUARIUM_SCREEN=trends AQUARIUM_TAPS="284,58"
shot trends_empty    AQUARIUM_SCENARIO=empty AQUARIUM_SCREEN=trends
shot settings_ok     AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings
shot settings_setup  AQUARIUM_SCENARIO=setup AQUARIUM_SCREEN=settings
shot settings_armed  AQUARIUM_SCENARIO=ok AQUARIUM_SCREEN=settings AQUARIUM_TAPS="160,375"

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
