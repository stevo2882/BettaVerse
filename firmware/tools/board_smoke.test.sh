#!/usr/bin/env bash
# Self-test for board_smoke.sh's home-network check (--check-host: no network, no npm).
#   firmware/tools/board_smoke.test.sh
set -uo pipefail
smoke="$(cd "$(dirname "$0")" && pwd)/board_smoke.sh"
fails=0
expect() {   # expect ok|refused HOST
  local want="$1" host="$2" got
  if "$smoke" --check-host "$host" >/dev/null 2>&1; then got=ok; else got=refused; fi
  if [[ $got != "$want" ]]; then echo "FAIL  $host: $got, expected $want"; fails=$((fails + 1)); fi
}

# Local hosts.
for h in aquarium.local aquarium-2.local localhost 127.0.0.1 10.0.0.5 10.255.255.255 \
         192.168.1.50 172.16.0.1 172.31.255.254 \
         http://aquarium.local https://192.168.1.50/ http://192.168.1.50:8080 http://localhost:8080/x; do
  expect ok "$h"
done

# Not local: public addresses and names, and names that only look local.
# regression (#44): a name starting with a private prefix (10.example.com) was accepted.
for h in example.com 8.8.8.8 172.15.0.1 172.32.0.1 192.169.1.1 11.0.0.1 \
         10.example.com 192.168.evil.net 127.attacker.org 172.16.x.io http://10.example.com/ \
         10.0.0.256 10.0.0 10.0.0.1.2 010.0.0.1x 'evil.com#x.local' 'evil.com?x.local' \
         'http://10.0.0.1@evil.com' 'aquarium.local@evil.com' local .local; do
  expect refused "$h"
done

if [[ $fails -gt 0 ]]; then echo "board_smoke.test: $fails failed"; exit 1; fi
echo "board_smoke.test: ok"
