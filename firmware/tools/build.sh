#!/usr/bin/env bash
# Compile the firmware sketches for the ESP32-S3 (Guition JC3248W535) with arduino-cli.
# Installs the pinned core + libraries from env.sh into firmware/.arduino/ (never your
# Arduino IDE setup). This is the same build CI runs.
#
#   firmware/tools/build.sh                     # setup (first run) + compile all sketches
#   firmware/tools/build.sh bringup_test        # compile just one sketch
#   firmware/tools/build.sh --clean [sketch]    # wipe firmware/.arduino first
set -euo pipefail
source "$(dirname "$0")/env.sh"

if [[ "${1:-}" == "--clean" ]]; then rm -rf "$WORK"; shift; fi
if [[ $# -gt 0 ]]; then SKETCHES=("$@"); else SKETCHES=("${ALL_SKETCHES[@]}"); fi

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

APP="$FW_DIR/aquarium_hq_screen"
# config.h is gitignored; compile with the example values when it's missing (CI, fresh clone).
made_config=0
if [[ ! -f "$APP/config.h" ]]; then
  cp "$APP/config.example.h" "$APP/config.h"; made_config=1
fi
cleanup() { if [[ $made_config == 1 ]]; then rm -f "$APP/config.h"; fi; }
trap cleanup EXIT

for name in "${SKETCHES[@]}"; do
  sketch="$FW_DIR/$name"
  [[ -f "$sketch/$name.ino" ]] || { echo "No sketch at $sketch/$name.ino" >&2; exit 1; }
  echo "==> Compiling $name for $FQBN"
  arduino-cli compile --fqbn "$FQBN" --warnings default \
    --build-path "$WORK/build/$name" --output-dir "$WORK/out/$name" "$sketch"
  # The file updates over Wi-Fi take (POST /api/update): checked like the board will.
  if [[ $name == aquarium_hq_screen ]]; then node "$FW_DIR/tools/check_bin.js" "$WORK/out/$name/$name.ino.bin"
  else node "$FW_DIR/tools/check_bin.js" "$WORK/out/$name/$name.ino.bin" --no-marker; fi
done
