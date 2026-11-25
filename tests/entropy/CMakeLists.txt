# Host tests for src/entropy (roadmap A7). Standalone:
#   cmake -S tests/entropy -B tests/entropy/build && cmake --build tests/entropy/build -j && ctest --test-dir tests/entropy/build
# Reference vectors: python3 tests/entropy/gen_vectors.py > tests/entropy/vectors.h
cmake_minimum_required(VERSION 3.16)
project(bothy_entropy_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(BOTHY_ROOT ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)
add_executable(test_entropy
  test_entropy.cpp
  ${BOTHY_ROOT}/src/entropy/Sha256.cpp
  ${BOTHY_ROOT}/src/entropy/HmacDrbg.cpp
  ${BOTHY_ROOT}/src/entropy/HealthTests.cpp
  ${BOTHY_ROOT}/src/entropy/Entropy.cpp)
target_include_directories(test_entropy PRIVATE ${BOTHY_ROOT}/src/entropy ${CMAKE_CURRENT_LIST_DIR})
target_compile_options(test_entropy PRIVATE -Wall -Wextra -Werror)

# ASan/UBSan when the toolchain can link them (Fedora needs libasan / libubsan installed).
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "-fsanitize=address,undefined")
set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=address,undefined")
check_cxx_source_compiles("int main() { return 0; }" BOTHY_HAVE_SANITIZERS)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)
if(BOTHY_HAVE_SANITIZERS)
  target_compile_options(test_entropy PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(test_entropy PRIVATE -fsanitize=address,undefined)
  message(STATUS "entropy tests: ASan + UBSan on")
else()
  message(STATUS "entropy tests: sanitizers not available, building without them")
endif()

enable_testing()
add_test(NAME entropy COMMAND test_entropy)
