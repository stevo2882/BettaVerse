# Shared by build.sh and flash.sh (source it; don't run it).
# Pinned toolchain: bump deliberately, then rebuild. CI caches on this file.
ESP32_CORE="esp32:esp32@3.3.13"
LIBS=("lvgl@9.2.2" "GFX Library for Arduino@1.7.0" "ArduinoJson@7.4.3" "OneWire@2.3.8" "DallasTemperature@4.0.6")
DRIVER_REPO="https://github.com/me-processware/JC3248W535-Driver"
DRIVER_COMMIT="c82abdaa173cf68e45fc9a5ae30bb20001ea798b"
# Board: ESP32S3 Dev Module, OPI PSRAM, 16MB flash, USB CDC on boot, 3MB app partition.
FQBN="esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,CDCOnBoot=cdc,FlashMode=dio,CPUFreq=240"

FW_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="$FW_DIR/.arduino"
ALL_SKETCHES=(aquarium_hq_screen bringup_test)

# Keep arduino-cli inside firmware/.arduino so it never touches the Arduino IDE setup.
export ARDUINO_DIRECTORIES_DATA="$WORK/data"
export ARDUINO_DIRECTORIES_USER="$WORK/user"
export ARDUINO_DIRECTORIES_DOWNLOADS="$WORK/staging"
export ARDUINO_BOARD_MANAGER_ADDITIONAL_URLS="https://espressif.github.io/arduino-esp32/package_esp32_index.json"
LIBDIR="$ARDUINO_DIRECTORIES_USER/libraries"
