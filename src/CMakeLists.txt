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

if(BOTHY_TARGET STREQUAL "tdeckmax")
  # Roadmap A2: toolchain proof only. A4 adds src/core and src/ui here.
  file(GLOB_RECURSE bothy_sources ${CMAKE_CURRENT_LIST_DIR}/boards/tdeckmax/*.cpp)
else()
  message(FATAL_ERROR "Unknown BOTHY_TARGET '${BOTHY_TARGET}'")
endif()

idf_component_register(SRCS ${bothy_sources}
                       INCLUDE_DIRS "." "${CMAKE_CURRENT_LIST_DIR}/../protocol/include"
                       PRIV_REQUIRES framework-arduinoespressif32)

# Rust protocol core built by protocol/build-xtensa-bothy.sh without rsLXST (roadmap A3, D3).
# Never link ratspeak's own prebuilt archives: they contain LXST code.
target_link_libraries(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../protocol/prebuilt/bothy-xtensa-esp32s3/small/libratspeak_protocol.a")
