cmake_minimum_required(VERSION 3.16)
project(bothy_sim C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(BOTHY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

# --- LVGL 8.3.11: same version as the LilyGO T-Deck-MAX repo and ratspeak-handheld (docs/04, docs/05). ---
# Offline: -DFETCHCONTENT_SOURCE_DIR_LVGL=<path to an lvgl 8.3.11 checkout>,
# e.g. references/T-Deck-MAX/lib/lvgl after scripts/fetch-references.sh.
include(FetchContent)
FetchContent_Declare(lvgl
  URL https://github.com/lvgl/lvgl/archive/refs/tags/v8.3.11.tar.gz
  URL_HASH SHA256=83b7325a4b78cbb19a39f3ac75346c8086926d7faeab5ff2d825c20da0bbdb46
  SOURCE_SUBDIR _no_cmake_  # fetch only; we compile the sources ourselves below
)
FetchContent_MakeAvailable(lvgl)

file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS ${lvgl_SOURCE_DIR}/src/*.c)
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC ${lvgl_SOURCE_DIR} ${BOTHY_ROOT}/src/ui)  # src/ui holds lv_conf.h
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE=1)
target_compile_options(lvgl PRIVATE -w)

# --- Portable Bothy code (shared with the firmware) ---
file(GLOB BOTHY_UI_SOURCES CONFIGURE_DEPENDS
  ${BOTHY_ROOT}/src/ui/*.cpp
  ${BOTHY_ROOT}/src/ui/apps/*.cpp
  ${BOTHY_ROOT}/src/ui/assets/*.c
)
add_library(bothy_ui STATIC ${BOTHY_UI_SOURCES})
target_include_directories(bothy_ui PUBLIC ${BOTHY_ROOT}/src/ui ${BOTHY_ROOT}/src)  # src: net/ (D45)
target_link_libraries(bothy_ui PUBLIC lvgl)
target_compile_options(bothy_ui PRIVATE -Wall -Wextra)

add_library(bothy_epd STATIC ${BOTHY_ROOT}/src/epd/EpdRefreshPolicy.cpp)
target_include_directories(bothy_epd PUBLIC ${BOTHY_ROOT}/src/epd)
target_compile_options(bothy_epd PRIVATE -Wall -Wextra)

# --- Simulator ---
find_package(SDL2 REQUIRED)
add_executable(bothy_sim main.cpp EpdPanelSim.cpp FakeBoot.cpp FakeBackend.cpp FakeRrc.cpp)
target_link_libraries(bothy_sim PRIVATE bothy_ui bothy_epd SDL2::SDL2)
target_compile_options(bothy_sim PRIVATE -Wall -Wextra)
target_include_directories(bothy_sim PRIVATE ${BOTHY_ROOT}/src)  # net/DataPolicy.h (D25)

# --- Host unit tests ---
enable_testing()
add_executable(test_refresh_policy tests/test_refresh_policy.cpp)
target_link_libraries(test_refresh_policy PRIVATE bothy_epd)
add_test(NAME refresh_policy COMMAND test_refresh_policy)

# Text helpers (sanitiser, SMS length) are plain C++: no LVGL needed.
add_executable(test_text tests/test_text.cpp ${BOTHY_ROOT}/src/ui/Text.cpp)
target_include_directories(test_text PRIVATE ${BOTHY_ROOT}/src/ui)
target_compile_options(test_text PRIVATE -Wall -Wextra)
add_test(NAME text COMMAND test_text)

# The real UI on the fake backend: what counts as read in a thread and in a room.
add_executable(test_read_state tests/test_read_state.cpp FakeBackend.cpp FakeRrc.cpp)
target_link_libraries(test_read_state PRIVATE bothy_ui)
target_include_directories(test_read_state PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${BOTHY_ROOT}/src)
target_compile_options(test_read_state PRIVATE -Wall -Wextra)
add_test(NAME read_state COMMAND test_read_state)

# Tools (D45): when the range test goes on and when it ends.
add_executable(test_tools tests/test_tools.cpp FakeBackend.cpp FakeRrc.cpp)
target_link_libraries(test_tools PRIVATE bothy_ui)
target_include_directories(test_tools PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${BOTHY_ROOT}/src)
target_compile_options(test_tools PRIVATE -Wall -Wextra)
add_test(NAME tools COMMAND test_tools)
