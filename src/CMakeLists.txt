# Sources of the Bothy ESP-IDF builds. ESP-IDF ignores PlatformIO's build_src_filter, so each env passes
# -DBOTHY_TARGET=<name> through board_build.cmake_extra_args and this file picks the sources.
# ratspeak's Arduino-only envs ignore this file.

# ESP-IDF first runs this file in script mode to collect requirements; cache variables such as
# BOTHY_TARGET are not visible there, so that pass only declares the requirements.
if(CMAKE_BUILD_EARLY_EXPANSION)
  idf_component_register(PRIV_REQUIRES framework-arduinoespressif32)
  return()
endif()

if(NOT DEFINED BOTHY_TARGET)
  message(FATAL_ERROR "BOTHY_TARGET is not set: add -DBOTHY_TARGET=... to board_build.cmake_extra_args")
endif()

set(src ${CMAKE_CURRENT_LIST_DIR})
if(BOTHY_TARGET STREQUAL "tdeckmax")
  file(GLOB_RECURSE bothy_sources
       ${src}/boards/tdeckmax/*.cpp
       ${src}/core/*.cpp ${src}/core/*.c)
  # Bothy UI and e-paper policy, shared with the simulator: same (non-recursive) globs as sim/CMakeLists.txt, so
  # ratspeak's own src/ui/lvgl and src/ui/canvas stay out.
  file(GLOB bothy_ui_sources
       ${src}/ui/*.cpp ${src}/ui/apps/*.cpp ${src}/ui/assets/*.c
       ${src}/epd/*.cpp ${src}/entropy/*.cpp
       ${src}/modem/*.cpp)  # telephony core (A6), started by the firmware in M3
  list(APPEND bothy_sources ${bothy_ui_sources})
  # Left out of the Bothy build:
  #  - core/voice: voice memos need rsLXST, which is not built (D3); the C header still declares its functions.
  #  - core/runtime/LvglApplication.cpp and core/input/HotkeyManager.cpp: ratspeak's own UI glue and its Ctrl-key
  #    shortcuts (used only by LvglApplication). Bothy's UI is src/ui behind src/ui/Backend.h.
  #  - core/compat: ratspeak's patched IDF 4.4.7 sources (Wi-Fi AP DHCP server, TLS for the release check, RTC
  #    init/sleep). vendor/esp_idf_compat/SdkVersion.h refuses any other SDK; Bothy is on IDF 5.5 and builds
  #    neither Wi-Fi nor the release check. TODO(M4): check that light sleep on IDF 5.5 needs no RTC patch.
  list(FILTER bothy_sources EXCLUDE REGEX "/core/voice/")
  list(FILTER bothy_sources EXCLUDE REGEX "/core/compat/")
  list(FILTER bothy_sources EXCLUDE REGEX "/core/input/HotkeyManager\\.cpp$")
  #  - Wi-Fi, TCP and AutoInterface: LoRa only (HAS_WIFI false, D1, docs/13-security.md section 8). The interface
  #    pump guards its calls with HAS_WIFI; the release check needs Wi-Fi too.
  list(FILTER bothy_sources EXCLUDE REGEX "/core/runtime/(WiFiConnection|NetworkCoordinator|FirmwareReleaseCheck)\\.cpp$")
  list(FILTER bothy_sources EXCLUDE REGEX "/core/transport/(TCPClientInterface|TcpClientSet|RnsAutoInterface|WiFiInterface)\\.cpp$")
  list(FILTER bothy_sources EXCLUDE REGEX "/core/runtime/LvglApplication\\.cpp$")
  set(bothy_includes "${src}/boards/tdeckmax" "${src}/core" "${src}/.." "${src}" "${src}/ui" "${src}/epd" "${src}/modem")
elseif(BOTHY_TARGET MATCHES "^test_")
  # Bring-up test envs (roadmap A5, docs/09): one small program each plus the shared helpers.
  if(NOT IS_DIRECTORY ${src}/bringup/${BOTHY_TARGET})
    message(FATAL_ERROR "No bring-up program src/bringup/${BOTHY_TARGET}")
  endif()
  file(GLOB bothy_sources ${src}/bringup/common/*.cpp ${src}/bringup/${BOTHY_TARGET}/*.cpp
       ${src}/boards/tdeckmax/hal/Xl9555.cpp)
  set(bothy_includes "${src}/bringup" "${src}/boards/tdeckmax" "${src}/core")
else()
  message(FATAL_ERROR "Unknown BOTHY_TARGET '${BOTHY_TARGET}'")
endif()

idf_component_register(SRCS ${bothy_sources}
                       INCLUDE_DIRS ${bothy_includes} "${CMAKE_CURRENT_LIST_DIR}/../protocol/include"
                       PRIV_REQUIRES framework-arduinoespressif32)

# Rust protocol core built by protocol/build-xtensa-bothy.sh without rsLXST (roadmap A3, D3).
# Never link ratspeak's own prebuilt archives: they contain LXST code.
target_link_libraries(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../protocol/prebuilt/bothy-xtensa-esp32s3/small/libratspeak_protocol.a")
