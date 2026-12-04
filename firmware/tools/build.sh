#!/usr/bin/env bash
# Compile aquarium_hq_screen for the ESP32-S3 (Guition JC3248W535) with arduino-cli.
# Installs a pinned core + libraries into firmware/.arduino/ so it never touches
# your Arduino IDE setup, and is the same build CI runs.
#
#   firmware/tools/build.sh            # setup (first run) + compile
#   firmware/tools/build.sh --clean    # wipe firmware/.arduino and start over
set -euo pipefail

# ---- pinned versions (bump deliberately, then rebuild) ----
ESP32_CORE="esp32:esp32@3.3.13"
LIBS=("lvgl@9.2.2" "GFX Library for Arduino@1.7.0" "ArduinoJson@7.4.3")
DRIVER_REPO="https://github.com/me-processware/JC3248W535-Driver"
DRIVER_COMMIT="c82abdaa173cf68e45fc9a5ae30bb20001ea798b"
# Board: ESP32S3 Dev Module, OPI PSRAM, 16MB flash, USB CDC on boot, 3MB app partition.
FQBN="esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,CDCOnBoot=cdc,FlashMode=dio,CPUFreq=240"

FW_DIR="$(cd "$(dirname "$0")/.." && pwd)"
SKETCH="$FW_DIR/aquarium_hq_screen"
WORK="$FW_DIR/.arduino"

if [[ "${1:-}" == "--clean" ]]; then rm -rf "$WORK"; fi

export ARDUINO_DIRECTORIES_DATA="$WORK/data"
export ARDUINO_DIRECTORIES_USER="$WORK/user"
export ARDUINO_DIRECTORIES_DOWNLOADS="$WORK/staging"
export ARDUINO_BOARD_MANAGER_ADDITIONAL_URLS="https://espressif.github.io/arduino-esp32/package_esp32_index.json"
export ARDUINO_LIBRARY_ENABLE_UNSAFE_INSTALL=true   # needed for --git-url
LIBDIR="$ARDUINO_DIRECTORIES_USER/libraries"

stamp="$WORK/.setup-$(echo "$ESP32_CORE ${LIBS[*]} $DRIVER_COMMIT" | shasum | cut -c1-12)"
if [[ ! -f "$stamp" ]]; then
  echo "==> Installing pinned core and libraries into $WORK"
  arduino-cli core update-index
  arduino-cli core install "$ESP32_CORE"
  arduino-cli lib update-index
  arduino-cli lib install "${LIBS[@]}"
  rm -rf "$LIBDIR/JC3248W535-Driver"
  git clone --quiet "$DRIVER_REPO" "$LIBDIR/JC3248W535-Driver"
  git -C "$LIBDIR/JC3248W535-Driver" checkout --quiet "$DRIVER_COMMIT"
  rm -rf "$LIBDIR/JC3248W535-Driver/.git"
  touch "$stamp"
fi

# The board's LVGL config sits next to lvgl/ in libraries/, as on a normal Arduino setup.
cp "$FW_DIR/lv_conf.board.h" "$LIBDIR/lv_conf.h"

# config.h is gitignored; compile with the example values when it's missing (CI, fresh clone).
made_config=0
if [[ ! -f "$SKETCH/config.h" ]]; then
  cp "$SKETCH/config.example.h" "$SKETCH/config.h"; made_config=1
fi
trap '[[ $made_config == 1 ]] && rm -f "$SKETCH/config.h"' EXIT

echo "==> Compiling $FQBN"
arduino-cli compile --fqbn "$FQBN" --warnings default \
  --build-path "$WORK/build" --output-dir "$WORK/out" "$SKETCH"
