# Host tests for src/audio (voice memos with upstream Codec2 700C, owner decision D21). Needs scripts/fetch-codec2.sh.
#   cmake -S tests/audio -B tests/audio/build && cmake --build tests/audio/build -j && ctest --test-dir tests/audio/build
# Builds:
#   bothy_codec2   Bothy's library exactly as the firmware gets it (src/audio/codec2.cmake)
#   c2enc, c2dec   upstream's own command-line tools, built from the same upstream sources with upstream's default
#                  settings (all modes, heap allocation), as the bit-exact reference (upstream/CMakeLists.txt).
#   bothy_codec2_plain, bothy_speech_signal   the library without sanitizers and the test signal, for stack_probe
#                  and for tools/interop/run.sh (which also uses c2enc / c2dec).
cmake_minimum_required(VERSION 3.16)
project(bothy_audio_tests C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

get_filename_component(BOTHY_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
include(${BOTHY_ROOT}/src/audio/codec2.cmake)

bothy_codec2_library(bothy_codec2)
add_subdirectory(upstream)

find_package(Threads REQUIRED)
add_executable(test_audio test_audio.cpp speech_signal.c)
target_link_libraries(test_audio PRIVATE bothy_codec2 m Threads::Threads)
target_compile_options(test_audio PRIVATE -Wall -Wextra -Werror)
# The optional rs_handheld_voice_profile in Codec2Voice.cpp is tested too.
target_compile_definitions(bothy_codec2 PRIVATE BOTHY_CODEC2_VOICE_PROFILE)
target_compile_options(bothy_codec2 PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Werror>")

# ASan/UBSan when the toolchain can link them (as tests/entropy).
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=address,undefined")
check_cxx_source_compiles("int main() { return 0; }" BOTHY_HAVE_SANITIZERS)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(BOTHY_HAVE_SANITIZERS)
  foreach(t test_audio bothy_codec2)
    target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  endforeach()
  target_link_options(test_audio PRIVATE -fsanitize=address,undefined)
  message(STATUS "audio tests: ASan + UBSan on")
else()
  message(STATUS "audio tests: sanitizers not available, building without them")
endif()

# Stack high-water of encode/decode, without sanitizers (their redzones would inflate it): a second copy of the library.
bothy_codec2_library(bothy_codec2_plain)
add_executable(stack_probe stack_probe.cpp speech_signal.c)
# For tools/interop (rust/build.rs links bothy_codec2_plain and this).
add_library(bothy_speech_signal STATIC speech_signal.c)
target_link_libraries(stack_probe PRIVATE bothy_codec2_plain Threads::Threads)
target_compile_options(stack_probe PRIVATE -Wall -Wextra -Werror)

enable_testing()
add_test(NAME audio COMMAND test_audio $<TARGET_FILE:c2enc> $<TARGET_FILE:c2dec> ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME audio_stack COMMAND stack_probe)
