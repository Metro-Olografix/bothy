#pragma once
#include <chrono>
#include <thread>
#include <cstring>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
inline uint32_t millis(){static auto t=std::chrono::steady_clock::now();return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-t).count());}
inline void vTaskDelay(unsigned ms){std::this_thread::sleep_for(std::chrono::milliseconds(ms));}
inline unsigned pdMS_TO_TICKS(unsigned ms){return ms;}
inline constexpr int pdPASS=1;
inline int xTaskCreate(void(*f)(void*),const char*,unsigned,void* arg,int,void*){std::thread(f,arg).detach();return pdPASS;}
inline void vTaskDelete(void*){}
