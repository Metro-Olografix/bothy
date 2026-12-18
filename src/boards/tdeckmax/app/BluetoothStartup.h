#pragma once
#include <cstddef>
namespace bothy::fw::btchat {
constexpr unsigned guardGeneration=49;
constexpr bool sufficientStartupHeap(std::size_t free,std::size_t largest){
 return free>=40*1024&&largest>=14*1024;
}
constexpr bool quarantinedAttempt(unsigned savedGeneration,bool pending){
 return savedGeneration==guardGeneration&&pending;
}
}
