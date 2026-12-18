#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace bothy::espchat {
constexpr size_t MaxText=160,MaxName=32,MaxPacket=240;
struct Line{std::string name,text;bool outgoing=false;};
struct Snapshot{bool active=false;uint32_t revision=0;uint8_t channel=0;std::vector<Line> lines;};
inline bool key(const std::string& hex,std::array<uint8_t,16>& out){
 if(hex.size()!=32)return false;
 auto val=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
 for(size_t i=0;i<16;++i){int a=val(hex[2*i]),b=val(hex[2*i+1]);if(a<0||b<0)return false;out[i]=uint8_t(a*16+b);}
 bool any=false;for(auto b:out)any|=b!=0;return any;
}
}
