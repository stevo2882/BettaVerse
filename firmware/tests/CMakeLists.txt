# Desktop unit tests for the firmware's JSON contract code (api_json.cpp).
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
add_executable(test_api_json test_api_json.cpp ${FW_DIR}/api_json.cpp)
# The simulator's stub Arduino.h is enough for api.h.
target_include_directories(test_api_json PRIVATE ../simulator/stubs ${FW_DIR})
target_link_libraries(test_api_json PRIVATE ArduinoJson)
target_compile_options(test_api_json PRIVATE -Wall -Wextra)
target_compile_definitions(test_api_json PRIVATE
  CONTRACT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/contract")

enable_testing()
add_test(NAME api_json COMMAND test_api_json)
