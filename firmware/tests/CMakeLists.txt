# Desktop unit tests for the firmware's portable code (no Arduino, LVGL or Wi-Fi).
#   cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(aquarium_fw_tests CXX)
set(CMAKE_CXX_STANDARD 17)

# Same ArduinoJson version the firmware pins (firmware/tools/env.sh).
include(FetchContent)
FetchContent_Declare(ArduinoJson
  GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG        v7.4.3
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(ArduinoJson)

set(FW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../aquarium_hq_screen")
enable_testing()

# JSON formats (api_json.cpp) against docs/contract/
add_executable(test_api_json test_api_json.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/metrics.cpp ${FW_DIR}/store.cpp)
target_include_directories(test_api_json PRIVATE ${FW_DIR})
target_link_libraries(test_api_json PRIVATE ArduinoJson)
target_compile_options(test_api_json PRIVATE -Wall -Wextra)
target_compile_definitions(test_api_json PRIVATE
  CONTRACT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/contract")
add_test(NAME api_json COMMAND test_api_json)

# Thresholds (metrics.cpp) and the on-device log (store.cpp)
add_executable(test_store test_store.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
target_include_directories(test_store PRIVATE ${FW_DIR})
target_compile_options(test_store PRIVATE -Wall -Wextra)
add_test(NAME store COMMAND test_store)

# The phone API routes (web_api.cpp) against a real store
add_executable(test_web test_web.cpp ${FW_DIR}/web_api.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/store.cpp
  ${FW_DIR}/metrics.cpp)
target_include_directories(test_web PRIVATE ${FW_DIR})
target_link_libraries(test_web PRIVATE ArduinoJson)
target_compile_options(test_web PRIVATE -Wall -Wextra)
add_test(NAME web COMMAND test_web)

# The web pages' JavaScript (web_pages.h): parses, and every id it looks up exists.
# Needs node; skipped (with a note) where it isn't installed.
find_program(NODE_EXE node)
if(NODE_EXE)
  add_test(NAME pages COMMAND ${NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/check_pages.js ${FW_DIR}/web_pages.h)
else()
  message(STATUS "node not found: skipping the web page check (tests/check_pages.js)")
endif()
