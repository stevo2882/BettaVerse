# Desktop tests for the firmware's portable code (no Arduino, LVGL or Wi-Fi), using doctest.
#   cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure
#   ./build/test_store -tc="*void*"   (one binary, matching test cases; -ltc lists them)
# With sanitizers (memory errors, undefined behaviour; CI runs this too):
#   cmake -B build-asan -DSANITIZE=address,undefined && cmake --build build-asan -j && ctest --test-dir build-asan --output-on-failure
# Data races (nightly CI): the same with -B build-tsan -DSANITIZE=thread
# Coverage of the portable files (clang; CI checks it against coverage-baseline.json):
#   cmake -B build-cov -DCOVERAGE=ON -DCMAKE_CXX_COMPILER=clang++ && cmake --build build-cov -j && node ../tools/coverage.js build-cov
cmake_minimum_required(VERSION 3.16)
project(aquarium_fw_tests CXX)
set(CMAKE_CXX_STANDARD 17)

option(WERROR "Treat compiler warnings as errors" ON)
option(COVERAGE "Build with clang source-based coverage (see tools/coverage.js)" OFF)
set(SANITIZE "" CACHE STRING "Sanitizers to build with, e.g. address,undefined or thread (empty = none)")
option(FUZZ "Also build libFuzzer targets fuzz_log, fuzz_csv, fuzz_web (clang with libFuzzer)" OFF)
if(FUZZ AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "FUZZ needs clang: add -DCMAKE_CXX_COMPILER=clang++")
endif()

if(SANITIZE)
  # Everything (doctest's main and the firmware sources too). Any UB report fails the test.
  add_compile_options(-fsanitize=${SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1)
  add_link_options(-fsanitize=${SANITIZE})
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC documents false positives from -Wmaybe-uninitialized with sanitizers; it fires inside
    # ArduinoJson's headers here. The plain host-test build keeps the warning.
    add_compile_options(-Wno-maybe-uninitialized)
  endif()
endif()

if(COVERAGE)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "COVERAGE needs clang: add -DCMAKE_CXX_COMPILER=clang++")
  endif()
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping -O0)
  add_link_options(-fprofile-instr-generate)
endif()

include(FetchContent)
# Same ArduinoJson version the firmware pins (firmware/tools/env.sh).
FetchContent_Declare(ArduinoJson
  GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG        v7.4.3
  GIT_SHALLOW    TRUE)
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG        v2.5.3
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(ArduinoJson doctest)

set(FW_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../aquarium_hq_screen")
enable_testing()

# doctest's main() and the shared helpers (support/test_support.h), built once.
add_library(test_main STATIC support/test_main.cpp)
target_include_directories(test_main PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_link_libraries(test_main PUBLIC doctest::doctest)

# A test binary: name, then sources (relative to FW_DIR for firmware files).
function(fw_test name)
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE ${FW_DIR})
  target_link_libraries(${name} PRIVATE test_main)
  target_compile_options(${name} PRIVATE -Wall -Wextra $<$<BOOL:${WERROR}>:-Werror>)
endfunction()

# JSON formats (api_json.cpp) against docs/contract/
fw_test(test_api_json test_api_json.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/metrics.cpp ${FW_DIR}/store.cpp)
target_link_libraries(test_api_json PRIVATE ArduinoJson)
target_compile_definitions(test_api_json PRIVATE
  CONTRACT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/contract")
add_test(NAME api_json COMMAND test_api_json)

# Thresholds (metrics.cpp) and the on-device log (store.cpp)
fw_test(test_store test_store.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
add_test(NAME store COMMAND test_store)

# Touch debounce (touch_filter.h)
fw_test(test_touch test_touch.cpp)
add_test(NAME touch COMMAND test_touch)

# The temperature probe's logic (probe.cpp)
fw_test(test_probe test_probe.cpp ${FW_DIR}/probe.cpp ${FW_DIR}/metrics.cpp)
add_test(NAME probe COMMAND test_probe)

# The fish buddy's mood and what it says (buddy.cpp)
fw_test(test_buddy test_buddy.cpp ${FW_DIR}/buddy.cpp ${FW_DIR}/metrics.cpp)
add_test(NAME buddy COMMAND test_buddy)

# Kid mode's PIN (kidlock.cpp)
fw_test(test_kidlock test_kidlock.cpp ${FW_DIR}/kidlock.cpp ${FW_DIR}/sha256.cpp)
add_test(NAME kidlock COMMAND test_kidlock)

# The names and the probe's pin, set from the phone page (settings.cpp)
fw_test(test_settings test_settings.cpp ${FW_DIR}/settings.cpp)
add_test(NAME settings COMMAND test_settings)

# The device password (auth.cpp) and its hash (sha256.cpp)
fw_test(test_auth test_auth.cpp ${FW_DIR}/auth.cpp ${FW_DIR}/sha256.cpp)
add_test(NAME auth COMMAND test_auth)

# Firmware updates over Wi-Fi: checking the file as it arrives (fw_update.cpp)
fw_test(test_fw_update test_fw_update.cpp ${FW_DIR}/fw_update.cpp)
add_test(NAME fw_update COMMAND test_fw_update)

# The log against power cuts, failing writes, old formats and several tasks (store.cpp)
# microSD card storage (card.cpp): copy, card missing, merge back
fw_test(test_card test_card.cpp ${FW_DIR}/card.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
add_test(NAME card COMMAND test_card)

fw_test(test_durability test_durability.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
find_package(Threads REQUIRED)
target_link_libraries(test_durability PRIVATE Threads::Threads)
target_compile_definitions(test_durability PRIVATE FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
add_test(NAME durability COMMAND test_durability)

# Edge cases: thresholds from metrics.cpp, entry ids, field limits, CSV, round-trips
fw_test(test_edges test_edges.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
target_link_libraries(test_edges PRIVATE ArduinoJson)
add_test(NAME edges COMMAND test_edges)

# The phone API routes (web_api.cpp) against a real store
fw_test(test_web test_web.cpp ${FW_DIR}/web_api.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/store.cpp
  ${FW_DIR}/metrics.cpp ${FW_DIR}/probe.cpp ${FW_DIR}/auth.cpp ${FW_DIR}/sha256.cpp
  ${FW_DIR}/fw_update.cpp ${FW_DIR}/kidlock.cpp ${FW_DIR}/settings.cpp)
target_link_libraries(test_web PRIVATE ArduinoJson)
target_compile_definitions(test_web PRIVATE CONTRACT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/contract")
add_test(NAME web COMMAND test_web)

# Fuzz targets (fuzz/): the log loader, CSV import and phone requests. Here each runs its seeds
# plus 300 mutations from a fixed seed (replay_main.cpp), so they build and pass on every PR,
# under the sanitizers too. -DFUZZ=ON (clang with libFuzzer, Linux) also builds fuzz_<name>
# for real fuzzing (nightly CI): ./build-fuzz/fuzz_web -max_total_time=180 corpus/ fuzz/seeds/web
set(FUZZ_DIR "${CMAKE_CURRENT_SOURCE_DIR}/fuzz")
set(FUZZ_SRCS_log ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
set(FUZZ_SRCS_csv ${FW_DIR}/api_json.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp)
set(FUZZ_SRCS_web ${FW_DIR}/web_api.cpp ${FW_DIR}/api_json.cpp ${FW_DIR}/store.cpp ${FW_DIR}/metrics.cpp ${FW_DIR}/probe.cpp
  ${FW_DIR}/auth.cpp ${FW_DIR}/sha256.cpp ${FW_DIR}/fw_update.cpp ${FW_DIR}/kidlock.cpp ${FW_DIR}/settings.cpp)
set(FUZZ_SEEDS_log ${FUZZ_DIR}/seeds/log ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/logs/v1-all-records/log)
set(FUZZ_SEEDS_csv ${FUZZ_DIR}/seeds/csv ${CMAKE_CURRENT_SOURCE_DIR}/../../docs/contract/export.csv)
set(FUZZ_SEEDS_web ${FUZZ_DIR}/seeds/web)
foreach(t log csv web)
  add_executable(replay_${t} ${FUZZ_DIR}/fuzz_${t}.cpp ${FUZZ_DIR}/replay_main.cpp ${FUZZ_SRCS_${t}})
  target_include_directories(replay_${t} PRIVATE ${FW_DIR} ${FUZZ_DIR})
  target_link_libraries(replay_${t} PRIVATE ArduinoJson)
  target_compile_options(replay_${t} PRIVATE -Wall -Wextra $<$<BOOL:${WERROR}>:-Werror>)
  add_test(NAME fuzz_${t}_seeds COMMAND replay_${t} -runs=300 ${FUZZ_SEEDS_${t}})
  if(FUZZ)
    add_executable(fuzz_${t} ${FUZZ_DIR}/fuzz_${t}.cpp ${FUZZ_SRCS_${t}})
    target_include_directories(fuzz_${t} PRIVATE ${FW_DIR} ${FUZZ_DIR})
    target_link_libraries(fuzz_${t} PRIVATE ArduinoJson)
    target_compile_options(fuzz_${t} PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -g -O1)
    target_link_options(fuzz_${t} PRIVATE -fsanitize=fuzzer,address,undefined)
  endif()
endforeach()

if(COVERAGE)
  # One profile per test process (%p), merged by tools/coverage.js.
  set_tests_properties(api_json probe buddy kidlock settings auth fw_update card store durability edges web PROPERTIES ENVIRONMENT
    "LLVM_PROFILE_FILE=${CMAKE_BINARY_DIR}/profiles/%p.profraw")
endif()

if(SANITIZE)
  # Stack traces for UB reports; leak checks where the platform has them (Linux, not Apple arm64).
  set_tests_properties(api_json probe buddy kidlock settings auth fw_update card store durability edges web fuzz_log_seeds fuzz_csv_seeds fuzz_web_seeds
    PROPERTIES ENVIRONMENT
    "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1;ASAN_OPTIONS=strict_string_checks=1:detect_stack_use_after_return=1:check_initialization_order=1;TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1")
endif()

# The web pages' JavaScript (web_pages.h): parses, and every id it looks up exists.
# Needs node; skipped (with a note) where it isn't installed.
find_program(NODE_EXE node)
if(NODE_EXE)
  add_test(NAME pages COMMAND ${NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/check_pages.js ${FW_DIR}/web_pages.h)
else()
  message(STATUS "node not found: skipping the web page check (tests/check_pages.js)")
endif()
