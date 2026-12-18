#pragma once
#include <cstdint>
#include <string>
namespace bothy::net {
inline bool ipv4(const std::string& s,uint32_t& v) {
    v=0; size_t i=0;
    for(int part=0;part<4;++part) {
        unsigned n=0,d=0;
        while(i<s.size() && s[i]>='0' && s[i]<='9') {
            if(++d>3 || (d>1 && s[i-d+1]=='0'))return false;
            n=n*10+unsigned(s[i++]-'0'); if(n>255)return false;
        }
        if(!d)return false;
        v=(v<<8)|n;
        if(part<3 && (i==s.size() || s[i++]!='.'))return false;
    }
    return i==s.size();
}
inline bool unicast(uint32_t v) { return v && (v>>24)!=0 && (v>>24)!=127 && (v>>24)<224; }
struct IPv4Config {
    bool manual=false;
    std::string address,mask,gateway,dns,dns2;
    bool operator==(const IPv4Config& b)const {
        return manual==b.manual && address==b.address && mask==b.mask && gateway==b.gateway && dns==b.dns && dns2==b.dns2;
    }
    bool valid()const {
        if(!manual)return true;
        uint32_t a,m,g,d,d2=0;
        if(!ipv4(address,a)||!ipv4(mask,m)||!ipv4(gateway,g)||!ipv4(dns,d)||
          (!dns2.empty()&&(!ipv4(dns2,d2)||!unicast(d2))))return false;
        const uint32_t host=~m;
        if(!m || host<3 || (host&(host+1)) || !unicast(a)||!unicast(g)||!unicast(d))return false;
        return (a&m)==(g&m) && a!=g && (a&host)!=0 && (a&host)!=host && (g&host)!=0 && (g&host)!=host;
    }
};
inline bool validNtpServer(const std::string& s) {
    if(s.empty()||s.size()>253)return false;
    uint32_t ip;if(ipv4(s,ip))return unicast(ip);
    bool numeric=true;size_t len=0; char prev=0;
    for(char c:s){
        if(c=='.'){if(!len||prev=='-')return false;len=0;}
        else {
            if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'))return false;
            if(!len&&c=='-')return false;
            if(++len>63)return false;
            if(c<'0'||c>'9')numeric=false;
        } prev=c;
    }
    return !numeric&&len&&prev!='-';
}
inline bool validEmergencyContact(const std::string& s) {
    // Only ordinary numbers, no short emergency/service codes, pause, USSD or AT metacharacters.
    size_t i=!s.empty()&&s[0]=='+'?1:0;const size_t n=s.size()-i;
    if(n<6||n>15)return false;
    for(;i<s.size();++i)if(s[i]<'0'||s[i]>'9')return false;
    return true;
}
}
