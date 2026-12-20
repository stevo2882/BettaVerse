# Desktop simulator: compiles the firmware's real ui.cpp against LVGL + SDL2.
#   cmake -B build && cmake --build build -j && ./build/aquarium_sim
cmake_minimum_required(VERSION 3.16)
project(aquarium_sim C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)

# Same LVGL major/minor the firmware is compile-checked against (see firmware/README.md).
set(LVGL_VERSION "v9.2.2" CACHE STRING "LVGL git tag to build against")

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)

# The simulator's own lv_conf.h (32-bit colour, SDL on). Never the board's.
set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)

include(FetchContent)
# Same ArduinoJson version the firmware pins (firmware/tools/env.sh), for web_api.cpp.
FetchContent_Declare(ArduinoJson
  GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG        v7.4.3
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(ArduinoJson)
FetchContent_Declare(lvgl
  GIT_REPOSITORY https://github.com/lvgl/lvgl.git
  GIT_TAG        ${LVGL_VERSION}
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(lvgl)
target_link_libraries(lvgl PUBLIC PkgConfig::SDL2)

set(FW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../aquarium_hq_screen")

add_executable(aquarium_sim
  main.cpp
  sim_api.cpp
  sim_http.cpp
  ${FW_DIR}/ui.cpp
  ${FW_DIR}/buddy.cpp
  ${FW_DIR}/web_api.cpp
  ${FW_DIR}/api_json.cpp
  ${FW_DIR}/metrics.cpp
  ${FW_DIR}/probe.cpp
  ${FW_DIR}/auth.cpp
  ${FW_DIR}/kidlock.cpp
  ${FW_DIR}/settings.cpp
  ${FW_DIR}/sha256.cpp
  ${FW_DIR}/fw_update.cpp
  ${FW_DIR}/card.cpp
  ${FW_DIR}/store.cpp)
target_include_directories(aquarium_sim PRIVATE ${FW_DIR})
target_link_libraries(aquarium_sim PRIVATE lvgl PkgConfig::SDL2 ArduinoJson)
