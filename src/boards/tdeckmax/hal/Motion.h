#pragma once
#include <cstdint>
namespace bothy::hal::motion {
struct Reading {bool ready=false,steps=false,fall=false,wake=false,still=false;uint32_t count=0,wakeEvent=0,fallEvent=0;};
bool begin(); // after I2C and expander power; never modifies sensor flash
void configure(bool step,bool wake,bool fall);
void poll(uint32_t now);
Reading reading();
void resetSteps();
}
