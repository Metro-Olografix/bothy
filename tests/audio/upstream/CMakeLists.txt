# Upstream Codec2 reference: the same upstream sources as bothy_codec2 (src/audio/codec2.cmake), built the way upstream
# builds them (no __EMBEDDED__, all speech modes, malloc), plus upstream's c2enc.c / c2dec.c unchanged. A separate
# directory so nothing set for Bothy's library can reach these targets.
add_library(codec2_upstream STATIC ${BOTHY_CODEC2_UPSTREAM_SOURCES})
target_include_directories(codec2_upstream PUBLIC ${BOTHY_CODEC2_INCLUDE_DIRS})
target_compile_options(codec2_upstream PRIVATE -O2 -w)
target_link_libraries(codec2_upstream PUBLIC m)
foreach(tool c2enc c2dec)
  add_executable(${tool} ${BOTHY_CODEC2_DIR}/src/${tool}.c)
  target_link_libraries(${tool} PRIVATE codec2_upstream)
  target_compile_options(${tool} PRIVATE -O2 -w)
endforeach()
