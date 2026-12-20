#!/usr/bin/env bash
# Smoke-test a real Aquarium HQ board over the home network (Playwright, firmware/e2e/board/).
#
#   firmware/tools/board_smoke.sh                    # http://aquarium.local, read-only
#   firmware/tools/board_smoke.sh 192.168.1.50       # by IP (the screen shows it)
#   firmware/tools/board_smoke.sh --writes           # also save + retry + remove one reading
#                                                    # and one care event (smoke-<time>)
#   firmware/tools/board_smoke.sh --record --writes  # and write docs/test-runs/<date>-<commit>.md:
#                                                    # this output + the release checklist to tick
#   BOARD_PASSWORD=... firmware/tools/board_smoke.sh --writes   # a board with a device password
#   firmware/tools/board_smoke.sh --check-host HOST  # only say if HOST is allowed (exit 0 or 2)
#
# Read-only checks: status (storage ok, clock set and within 2 min of this computer, on the
# home network), every GET route in its docs/contract/ shape and under 2 s, the export header,
# 405 on wrong methods, and the phone page in Chromium with nothing from another host.
# It never scans or changes Wi-Fi, flashes, or erases. --writes leaves the visible data as it
# was; the log keeps the removal records (that's how removing works).
# Only local hosts (*.local, private or loopback IPs, localhost): never the internet.
# Needs the e2e packages once: cd firmware/e2e && npm ci && npx playwright install chromium
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
e2e="$repo/firmware/e2e"

writes=0 record=0 check_only=0 host=""
for a in "$@"; do
  case "$a" in
    --writes) writes=1 ;;
    --record) record=1 ;;
    --check-host) check_only=1 ;;
    -h|--help) sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    -*) echo "unknown option $a (see --help)" >&2; exit 2 ;;
    *) host="$a" ;;
  esac
done
host="${host:-aquarium.local}"
case "$host" in http://*|https://*) url="$host" ;; *) url="http://$host" ;; esac
url="${url%/}"

# Home network only: localhost, a *.local name, or a loopback or private IPv4 address.
# Matched on the whole host, not a prefix: 10.example.com is a public name. Only plain
# host[:port] is accepted, so nothing like user@host, #, ? or a bracketed address can make
# curl or the browser go somewhere else than the name checked here.
local_host() {   # local_host NAME: 0 if it's on the home network
  local n="$1" label='[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?' o='(25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])'
  local ip="^$o\\.$o\\.$o\\.$o\$" local_name="^($label\\.)+local\$"
  [[ $n == localhost || $n =~ $local_name ]] && return 0
  [[ $n =~ $ip ]] || return 1
  local a="${BASH_REMATCH[1]}" b="${BASH_REMATCH[2]}"
  [[ $a == 127 || $a == 10 || ($a == 192 && $b == 168) || ($a == 172 && $b -ge 16 && $b -le 31) ]]
}
hostport="${url#*://}"; hostport="${hostport%%/*}"
name="$hostport"
[[ $hostport =~ ^(.*):[0-9]{1,5}$ ]] && name="${BASH_REMATCH[1]}"
if ! local_host "$name"; then
  echo "board_smoke: $hostport isn't a local host (localhost, *.local or a private IP); refusing" >&2
  exit 2
fi
if [[ $check_only == 1 ]]; then echo "board_smoke: $name is a local host"; exit 0; fi

if [[ ! -d "$e2e/node_modules/@playwright/test" ]]; then
  echo "board_smoke: run once first: cd firmware/e2e && npm ci && npx playwright install chromium" >&2
  exit 2
fi
if ! curl -fs -m 10 -o /dev/null "$url/api/status"; then
  echo "board_smoke: no answer from $url/api/status (is the board on, and this computer on the same network?)" >&2
  exit 1
fi

mode="read-only"; [[ $writes == 1 ]] && mode="read-only + writes"
echo "board_smoke: $url ($mode)"
out="$(mktemp -t board_smoke.XXXXXX)"
trap 'rm -f "$out"' EXIT
set +e
(cd "$e2e" && BOARD_URL="$url" BOARD_WRITES="$writes" npx playwright test --project=board --reporter=list) 2>&1 | tee "$out"
status=${PIPESTATUS[0]}
set -e

if [[ $record == 1 ]]; then
  commit="$(git -C "$repo" rev-parse --short HEAD)"
  dirty=""; git -C "$repo" diff --quiet HEAD -- firmware/aquarium_hq_screen || dirty=" (with uncommitted firmware changes)"
  day="$(date +%Y-%m-%d)"
  file="$repo/docs/test-runs/$day-$commit.md"
  n=2; while [[ -e "$file" ]]; do file="$repo/docs/test-runs/$day-$commit-$n.md"; n=$((n + 1)); done
  result="passed"; [[ $status != 0 ]] && result="FAILED (exit $status)"
  {
    echo "# Board test run $day, $commit"
    echo
    echo "- Firmware: \`$commit\`$dirty, as flashed from this checkout (check the board runs it)"
    echo "- Board: $url, $(date '+%Y-%m-%d %H:%M %Z')"
    echo "- Smoke test ($mode): **$result**"
    echo
    sed -n '/^## Release checklist/,$p' "$repo/docs/test-runs/TEMPLATE.md"
    echo
    echo "## Smoke test output"
    echo
    echo '```'
    sed 's/\x1b\[[0-9;]*m//g' "$out"
    echo '```'
  } > "$file"
  echo "board_smoke: recorded in ${file#$repo/}: tick the checklist (gitignored: it holds your network and readings)"
fi
exit "$status"
