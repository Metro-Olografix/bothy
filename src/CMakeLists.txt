# Sources of the Bothy ESP-IDF builds. ESP-IDF ignores PlatformIO's build_src_filter, so each env passes
# -DBOTHY_TARGET=<name> through board_build.cmake_extra_args and this file picks the sources.
# ratspeak's Arduino-only envs ignore this file.

# ESP-IDF first runs this file in script mode to collect requirements; cache variables such as
# BOTHY_TARGET are not visible there, so that pass only declares the requirements.
if(CMAKE_BUILD_EARLY_EXPANSION)
  idf_component_register(PRIV_REQUIRES framework-arduinoespressif32 esp_psram nvs_flash esp_wifi esp_netif mbedtls bt esp_http_client chmorgan__esp-libhelix-mp3)
  return()
endif()

if(NOT DEFINED BOTHY_TARGET)
  message(FATAL_ERROR "BOTHY_TARGET is not set: add -DBOTHY_TARGET=... to board_build.cmake_extra_args")
endif()

set(src ${CMAKE_CURRENT_LIST_DIR})
if(BOTHY_TARGET STREQUAL "tdeckpro")
  file(GLOB_RECURSE bothy_sources
       ${src}/boards/tdeckpro/*.cpp ${src}/boards/tdeckpro/hal/bosch/*.c
       ${src}/core/*.cpp ${src}/core/*.c)
  # Bothy UI and e-paper policy, shared with the simulator: same (non-recursive) globs as sim/CMakeLists.txt.
  file(GLOB bothy_ui_sources
       ${src}/ui/*.cpp ${src}/ui/apps/*.cpp ${src}/ui/assets/*.c
       ${src}/epd/*.cpp ${src}/entropy/*.cpp
       ${src}/modem/*.cpp)  # telephony core (A6), started by the firmware in M3
  list(APPEND bothy_sources ${bothy_ui_sources})
  # Left out: core/voice/AudioDevice.cpp, ratspeak's board-specific audio. The T-Deck Pro has its own
  # (boards/tdeckpro/audio/AudioDevice.cpp). The rest of core/voice is the voice-note pipeline (D21).
  list(FILTER bothy_sources EXCLUDE REGEX "/core/voice/AudioDevice\\.cpp$")
  set(bothy_includes "${src}/boards/tdeckpro" "${src}/core" "${src}/.." "${src}" "${src}/ui" "${src}/epd" "${src}/modem")
elseif(BOTHY_TARGET MATCHES "^test_")
  # Bring-up test envs (roadmap A5, docs/09): one small program each plus the shared helpers.
  if(NOT IS_DIRECTORY ${src}/bringup/${BOTHY_TARGET})
    message(FATAL_ERROR "No bring-up program src/bringup/${BOTHY_TARGET}")
  endif()
  file(GLOB bothy_sources ${src}/bringup/common/*.cpp ${src}/bringup/${BOTHY_TARGET}/*.cpp
       ${src}/boards/tdeckpro/hal/Xl9555.cpp)
  set(bothy_includes "${src}/bringup" "${src}/boards/tdeckpro" "${src}/core")
else()
  message(FATAL_ERROR "Unknown BOTHY_TARGET '${BOTHY_TARGET}'")
endif()

idf_component_register(SRCS ${bothy_sources}
                       INCLUDE_DIRS ${bothy_includes} "${CMAKE_CURRENT_LIST_DIR}/../protocol/include"
                       PRIV_REQUIRES framework-arduinoespressif32 esp_psram nvs_flash esp_wifi esp_netif mbedtls bt esp_http_client chmorgan__esp-libhelix-mp3)

# Rust protocol core built by protocol/build-xtensa-bothy.sh without rsLXST (roadmap A3, D3).
# Never link ratspeak's own prebuilt archives: they contain LXST code.
target_link_libraries(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../protocol/prebuilt/bothy-xtensa-esp32s3/small/libratspeak_protocol.a")

if(BOTHY_TARGET STREQUAL "tdeckpro")
  # Voice notes (D21): upstream Codec2 700C (LGPL-2.1) + Bothy's voice codec C ABI adapter. Needs
  # scripts/fetch-codec2.sh. src/audio/*.cpp is NOT in the source globs: the library defines those symbols.
  include(${CMAKE_CURRENT_LIST_DIR}/audio/codec2.cmake)
  bothy_codec2_library(bothy_codec2)
  target_compile_definitions(bothy_codec2 PRIVATE BOTHY_CODEC2_VOICE_PROFILE)
  target_link_libraries(${COMPONENT_LIB} PRIVATE bothy_codec2)
endif()

# V4.6: optimize UI/application code for size without disabling features, checks or debugging symbols.
if(BOTHY_TARGET STREQUAL "tdeckpro" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12)
  target_compile_options(${COMPONENT_LIB} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Oz>")
endif()


# Generated immutable map arrays can share identical storage. Their addresses
# are never used as identity; the per-face mutable glyph caches stay distinct.
if(BOTHY_TARGET STREQUAL "tdeckpro" AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
  set_source_files_properties("${src}/ui/assets/font_ink.c" PROPERTIES COMPILE_OPTIONS "-fmerge-all-constants")
endif()

# Pinned SSH-2 dependency; fail the build rather than expose a broken app.
if(BOTHY_TARGET STREQUAL "tdeckpro")
  if(NOT BOTHY_SSH2_PROBE_DIR)
    set(BOTHY_SSH2_PROBE_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/libssh2-1.11.1")
  endif()
  include("${src}/ssh/libssh2.cmake")
endif()
