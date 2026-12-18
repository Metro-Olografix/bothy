# Host tests for the portable telephony core (src/modem, roadmap step A6). Standard C++17, no downloads.
#
#   cmake -S tests/host -B tests/host/build && cmake --build tests/host/build -j && ctest --test-dir tests/host/build
#
# Tests are built with -Wall -Wextra -Wpedantic and ASan + UBSan (BOTHY_SANITIZE, on by default).
# Coverage-guided fuzzing needs clang's libFuzzer:
#
#   cmake -S tests/host -B tests/host/build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DBOTHY_FUZZ=ON
#   cmake --build tests/host/build-fuzz -j
#   tests/host/build-fuzz/fuzz_pdu -max_total_time=1800 tests/host/fuzz/corpus/pdu   (also fuzz_at, fuzz_modem, fuzz_cbm)
#
# Without BOTHY_FUZZ the same fuzz entry points are built with a replay driver (fuzz/replay_main.cpp) and run by
# ctest over the seed corpus plus fixed-seed random inputs.
cmake_minimum_required(VERSION 3.16)
# Prefer clang when no compiler was chosen: libFuzzer needs it, and its sanitizer runtime is self-contained (some
# distributions ship gcc without libasan).
if(NOT DEFINED CMAKE_CXX_COMPILER AND NOT DEFINED ENV{CXX})
  find_program(BOTHY_CLANGXX clang++)
  if(BOTHY_CLANGXX)
    set(CMAKE_CXX_COMPILER ${BOTHY_CLANGXX})
  endif()
endif()
project(bothy_modem_host_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(BOTHY_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" ON)
option(BOTHY_FUZZ "Build libFuzzer targets (clang only)" OFF)

set(BOTHY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(WARN -Wall -Wextra -Wpedantic)
set(SAN -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)

file(GLOB MODEM_SOURCES CONFIGURE_DEPENDS ${BOTHY_ROOT}/src/modem/*.cpp)

function(bothy_modem_lib name extra_flags)
  add_library(${name} STATIC ${MODEM_SOURCES})
  target_include_directories(${name} PUBLIC ${BOTHY_ROOT}/src/modem)
  target_compile_options(${name} PRIVATE ${WARN} ${extra_flags})
endfunction()

if(BOTHY_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "BOTHY_FUZZ needs clang (libFuzzer): -DCMAKE_CXX_COMPILER=clang++")
  endif()
  set(FUZZ_FLAGS -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
  bothy_modem_lib(bothy_modem_fuzz "${FUZZ_FLAGS}")
  foreach(t pdu at modem cbm cmux)
    add_executable(fuzz_${t} fuzz/fuzz_${t}.cpp)
    target_include_directories(fuzz_${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(fuzz_${t} PRIVATE ${WARN} -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -g)
    target_link_options(fuzz_${t} PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_libraries(fuzz_${t} PRIVATE bothy_modem_fuzz)
  endforeach()
  return()
endif()

if(BOTHY_SANITIZE)
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
  set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=address,undefined")
  check_cxx_source_compiles("int main() { return 0; }" BOTHY_SAN_WORKS)
  unset(CMAKE_REQUIRED_FLAGS)
  unset(CMAKE_REQUIRED_LINK_OPTIONS)
  if(NOT BOTHY_SAN_WORKS)
    message(WARNING "ASan/UBSan do not link with ${CMAKE_CXX_COMPILER} (runtime missing?): building without them. "
                    "Use -DCMAKE_CXX_COMPILER=clang++.")
    set(BOTHY_SANITIZE OFF)
  endif()
endif()

if(BOTHY_SANITIZE)
  bothy_modem_lib(bothy_modem "${SAN}")
  target_link_options(bothy_modem PUBLIC ${SAN})
else()
  bothy_modem_lib(bothy_modem "")
endif()

enable_testing()

foreach(t line_reader at_parse pdu concat cbs core cmux)
  add_executable(test_${t} test_${t}.cpp)
  target_compile_options(test_${t} PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
  target_link_libraries(test_${t} PRIVATE bothy_modem)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# test_text also checks that the modem's display sanitiser agrees with the UI's (src/ui/Text.cpp, plain C++).
add_executable(test_text test_text.cpp ${BOTHY_ROOT}/src/ui/Text.cpp)
target_include_directories(test_text PRIVATE ${BOTHY_ROOT}/src/ui)
target_compile_options(test_text PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_libraries(test_text PRIVATE bothy_modem)
add_test(NAME text COMMAND test_text)

# LTE data on demand (D25): header-only policy shared by the firmware and the simulator.
add_executable(test_data_policy test_data_policy.cpp)
target_include_directories(test_data_policy PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_data_policy PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_data_policy PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME data_policy COMMAND test_data_policy)

# Wi-Fi / LTE uplink choice (D29).
add_executable(test_link_policy test_link_policy.cpp)
target_include_directories(test_link_policy PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_link_policy PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_link_policy PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME link_policy COMMAND test_link_policy)

# Power (D38): GNSS on demand and the rows of the power log on the SD card.
foreach(t gnss_policy power_row)
  add_executable(test_${t} test_${t}.cpp)
  target_include_directories(test_${t} PRIVATE ${BOTHY_ROOT}/src)
  target_compile_options(test_${t} PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
  target_link_options(test_${t} PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# Key order between the shell and LVGL (src/ui/InputQueue.h, owner report 2026-12-09: half-sent messages).
add_executable(test_input_queue test_input_queue.cpp)
target_include_directories(test_input_queue PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_input_queue PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_input_queue PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME input_queue COMMAND test_input_queue)

# One action per press of a touch key (src/ui/TouchKeyFilter.h, owner report 2026-12-10: back counted twice).
add_executable(test_touch_keys test_touch_keys.cpp)
target_include_directories(test_touch_keys PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_touch_keys PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_touch_keys PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME touch_keys COMMAND test_touch_keys)

# RRC hubs kept across a reboot (src/core/protocol/RrcHubStore.h, 2026-12-10).
add_executable(test_rrc_hub_store test_rrc_hub_store.cpp)
target_include_directories(test_rrc_hub_store PRIVATE ${BOTHY_ROOT}/src/core)
target_compile_options(test_rrc_hub_store PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_rrc_hub_store PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME rrc_hub_store COMMAND test_rrc_hub_store)

# Propagation candidates kept across a reboot (src/core/protocol/PropagationNodes.h, 2026-12-09).
add_executable(test_propagation_nodes test_propagation_nodes.cpp)
target_include_directories(test_propagation_nodes PRIVATE ${BOTHY_ROOT}/src/core ${BOTHY_ROOT}/protocol/include)
target_compile_options(test_propagation_nodes PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_propagation_nodes PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME propagation_nodes COMMAND test_propagation_nodes)

# GNSS time from UBX-NAV-TIMEUTC before a fix (src/core/hal/UbxTime.h, 2026-12-09).
add_executable(test_ubx_time test_ubx_time.cpp)
target_include_directories(test_ubx_time PRIVATE ${BOTHY_ROOT}/src/core)
target_compile_options(test_ubx_time PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_ubx_time PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME ubx_time COMMAND test_ubx_time)

# Fuzz entry points replayed over the seed corpus and fixed-seed random inputs.
foreach(t pdu at modem cbm cmux)
  add_executable(replay_${t} fuzz/fuzz_${t}.cpp fuzz/replay_main.cpp)
  target_include_directories(replay_${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_options(replay_${t} PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
  target_link_libraries(replay_${t} PRIVATE bothy_modem)
endforeach()
add_test(NAME fuzz_replay_pdu COMMAND replay_pdu ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/pdu --random 20000)
add_test(NAME fuzz_replay_at COMMAND replay_at ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/at --random 20000)
add_test(NAME fuzz_replay_cbm COMMAND replay_cbm ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/cbm --random 20000)
add_test(NAME fuzz_replay_modem COMMAND replay_modem ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/modem --random 300)

# TCA8418 matrix decoding including Shift+Mic=0 (device user report).
add_executable(test_keyboard_map test_keyboard_map.cpp)
target_include_directories(test_keyboard_map PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_keyboard_map PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_keyboard_map PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME keyboard_map COMMAND test_keyboard_map)

# Runtime GPIO0 lock key edge debouncing, independently of Arduino.
add_executable(test_side_button test_side_button.cpp)
target_include_directories(test_side_button PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_side_button PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_side_button PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME side_button COMMAND test_side_button)

add_executable(test_wallpaper test_wallpaper.cpp)
target_include_directories(test_wallpaper PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_wallpaper PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_wallpaper PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME wallpaper COMMAND test_wallpaper)

add_executable(test_network_emergency test_network_emergency.cpp)
target_include_directories(test_network_emergency PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_network_emergency PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_network_emergency PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME network_emergency COMMAND test_network_emergency)

add_executable(test_motion_arcade test_motion_arcade.cpp)
target_compile_options(test_motion_arcade PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_motion_arcade PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME motion_arcade COMMAND test_motion_arcade)
add_executable(test_i18n test_i18n.cpp)
target_compile_options(test_i18n PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_i18n PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME i18n COMMAND test_i18n)
add_executable(test_bt_file test_bt_file.cpp)
target_compile_options(test_bt_file PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_bt_file PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME bt_file COMMAND test_bt_file)
add_executable(test_notifications_scores test_notifications_scores.cpp)
target_compile_options(test_notifications_scores PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_notifications_scores PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME notifications_scores COMMAND test_notifications_scores)

add_executable(test_utilities test_utilities.cpp)
target_compile_options(test_utilities PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_utilities PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME utilities COMMAND test_utilities)

add_executable(test_v47_utility test_v47_utility.cpp)
target_include_directories(test_v47_utility PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_v47_utility PRIVATE ${WARN} $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_v47_utility PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME v47_utility COMMAND test_v47_utility)

add_executable(test_alarm_ssh test_alarm_ssh.cpp)
target_include_directories(test_alarm_ssh PRIVATE ${BOTHY_ROOT}/src)
target_compile_options(test_alarm_ssh PRIVATE ${WARN} -UNDEBUG $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
target_link_options(test_alarm_ssh PRIVATE $<$<BOOL:${BOTHY_SANITIZE}>:${SAN}>)
add_test(NAME alarm_ssh COMMAND test_alarm_ssh)
