#pragma once
#include <cstdlib>
#include <cstdint>
using BaseType_t = int;
#define pdPASS 1
#define tskNO_AFFINITY 0x7FFFFFFF
#define pdMS_TO_TICKS(ms) (ms)
#define configASSERT(x) ((x) ? (void)0 : std::abort())
