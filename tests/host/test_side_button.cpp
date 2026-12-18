#include "boards/tdeckmax/hal/SideButton.h"
#include <cstdio>
#include <cstdlib>
using bothy::hal::SideButton;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
int main() {
    SideButton b;
    CHECK(!b.sample(false,0));
    CHECK(!b.sample(true,100));
    CHECK(!b.sample(false,105)); // contact bounce
    CHECK(!b.sample(true,107));
    CHECK(!b.sample(true,136));
    CHECK(b.sample(true,137));   // stable 30 ms, exactly one
    CHECK(!b.sample(true,1000)); // hold
    CHECK(!b.sample(false,1010));
    CHECK(!b.sample(true,1015)); // release bounce
    CHECK(!b.sample(false,1020));
    CHECK(!b.sample(false,1050));
    CHECK(!b.sample(true,1060));
    CHECK(b.sample(true,1090));
    CHECK(!b.sample(true,10000));
    SideButton held;
    CHECK(!held.sample(true,0)); // held when poll starts
    CHECK(!held.sample(true,1000));
    CHECK(!held.sample(false,1001));
    CHECK(!held.sample(false,1031));
    CHECK(!held.sample(true,1032));
    CHECK(held.sample(true,1062));
    SideButton wrap;
    CHECK(!wrap.sample(false,UINT32_MAX-40));
    CHECK(!wrap.sample(true,UINT32_MAX-15));
    CHECK(!wrap.sample(true,13));
    CHECK(wrap.sample(true,14));
    CHECK(!wrap.sample(true,15));
    std::puts("PASS: BOOT button initial-hold suppression, bounce, hold, second press and timer wrap.");
}
