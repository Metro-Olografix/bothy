#include "ui/Wallpaper.h"
#include <cstdio>
#include <cstdlib>
#include <random>
using namespace bothy::ui::wallpaper;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
using File=std::array<uint8_t,fileSize>;
void w32(File& a,size_t at,uint32_t v) { for(int i=0;i<4;i++) a[at+i]=uint8_t(v>>(i*8)); }
File sample() {
    File a{};a[0]='B';a[1]='M';w32(a,2,fileSize);w32(a,10,header);w32(a,14,40);
    w32(a,18,width);w32(a,22,height);a[26]=1;a[28]=1;w32(a,34,bmpPitch*height);w32(a,46,2);
    a[54]=a[55]=a[56]=255;
    a[header]=0x80;a[header+(height-1)*bmpPitch]=0x42;
    return a;
}
int main() {
    Pixels p{}, prior{};auto a=sample();
    CHECK(decode(a.data(),a.size(),p));
    CHECK(p[0]==255 && p[4]==0 && p[7]==255 && p[8]==0x42 && p[8+(height-1)*pitch]==0x80);
    prior=p;
    for(size_t n=0;n<a.size();++n) CHECK(!decode(a.data(),n,p) && p==prior);
    CHECK(!decode(nullptr,a.size(),p)); CHECK(!decode(a.data(),a.size()+1,p));
    for(auto offset:{2,6,10,14,18,22,26,28,30,34,46,54,58}) {
        auto b=a;b[offset]^=0x40; CHECK(!decode(b.data(),b.size(),p) && p==prior);
    }
    auto b=a;w32(b,22,0u-uint32_t(height));CHECK(decode(b.data(),b.size(),p));CHECK(p[8]==0x80);
    b=a;for(int i=0;i<3;i++){b[54+i]=0;b[58+i]=255;}
    CHECK(decode(b.data(),b.size(),p));CHECK(p[8]==uint8_t(~0x42));
    // Random invalid/mutated files under ASan/UBSan, no data-dependent allocation.
    std::mt19937 rng(12345);
    for(int i=0;i<5000;i++){
        b=a;auto at=rng()%b.size(); b[at]=uint8_t(rng());
        prior=p; if(!decode(b.data(),b.size(),p)) CHECK(p==prior);
    }
    std::puts("PASS: fixed geometry, palette/order, strict size, malformed headers, 5000 seeded mutations");
}
