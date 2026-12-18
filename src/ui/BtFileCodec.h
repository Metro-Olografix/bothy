#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace bothy::bt {
constexpr size_t fileLimit=4096;
// Bounded basename only. No path components, control chars, or hidden files.
inline bool safeName(const std::string& n){
 if(n.empty()||n.size()>32||n.front()=='.'||n==".."||n.find("..")!=std::string::npos)return false;
 for(unsigned char c:n)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return false;
 return true;
}
struct FileTransfer {
 std::string name,data;size_t expected=0;bool receiving=false,ready=false;
 void clear(){name.clear();data.clear();expected=0;receiving=ready=false;}
 bool accept(const std::string& f){
  if(f.empty())return false;
  switch(uint8_t(f[0])){
   case 2:{
    if(receiving||ready||f.size()<4)return false;
    size_t n=uint8_t(f[1])|(size_t(uint8_t(f[2]))<<8);
    auto label=f.substr(3);
    if(n==0||n>fileLimit||!safeName(label))return false;
    name=label;expected=n;data.clear();receiving=true;return true;}
   case 3:if(!receiving||f.size()<2||data.size()+f.size()-1>expected){clear();return false;}data+=f.substr(1);return true;
   case 4:if(!receiving||f.size()!=1||data.size()!=expected){clear();return false;}receiving=false;ready=true;return true;
   default:return false;
  }
 }
};
inline std::vector<std::string> frames(const std::string& name,const std::string& data,size_t mtu){
 if(!safeName(name)||data.empty()||data.size()>fileLimit||mtu<name.size()+3||mtu<2)return {};
 std::vector<std::string> v;std::string h{char(2),char(data.size()&255),char(data.size()>>8)};v.push_back(h+name);
 for(size_t i=0;i<data.size();i+=mtu-1)v.push_back(std::string(1,3)+data.substr(i,mtu-1));
 v.push_back(std::string(1,4));return v;
}
}
