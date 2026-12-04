#!/usr/bin/env bash
# Build one sketch, upload it to the board over USB, then open the serial monitor.
#
#   firmware/tools/flash.sh bringup_test            # auto-detects the port
#   firmware/tools/flash.sh aquarium_hq_screen /dev/cu.usbmodem1101
#
# Ctrl-C leaves the monitor. If upload can't connect: hold BOOT, tap RST, release BOOT,
# then run it again.
set -euo pipefail
source "$(dirname "$0")/env.sh"

name="${1:-}"
if [[ -z "$name" ]]; then
  echo "usage: $0 <$(IFS="|"; echo "${ALL_SKETCHES[*]}")> [port]" >&2; exit 2
fi
port="${2:-}"

# Never flash the app with the placeholder Wi-Fi settings.
if [[ "$name" == "aquarium_hq_screen" && ! -f "$FW_DIR/aquarium_hq_screen/config.h" ]]; then
  echo "Missing aquarium_hq_screen/config.h: copy config.example.h and fill in Wi-Fi + API_BASE." >&2
  exit 1
fi

if [[ -z "$port" ]]; then
  ports=()
  for p in /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* /dev/ttyACM* /dev/ttyUSB*; do
    [[ -e "$p" ]] && ports+=("$p")
  done
  if [[ ${#ports[@]} -eq 0 ]]; then
    echo "No USB serial port found. Plug the board in with a data-capable USB-C cable." >&2; exit 1
  elif [[ ${#ports[@]} -gt 1 ]]; then
    echo "Several ports found (${ports[*]}); pass one as the second argument." >&2; exit 1
  fi
  port="${ports[0]}"
fi

"$FW_DIR/tools/build.sh" "$name"
echo "==> Uploading $name to $port"
arduino-cli upload --fqbn "$FQBN" --port "$port" --input-dir "$WORK/out/$name" "$FW_DIR/$name"
echo "==> Serial monitor on $port (Ctrl-C to quit)"
sleep 1
arduino-cli monitor --port "$port" --config baudrate=115200
