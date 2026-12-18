#pragma once
#include <string_view>
#include <string>
#include <cstdint>
namespace bothy::modem {
enum class SimAction:uint8_t { Info, Pin, Puk, Ussd, Cancel };
inline bool simDigits(std::string_view s,size_t lo,size_t hi){
 if(s.size()<lo||s.size()>hi)return false;
 for(char c:s)if(c<'0'||c>'9')return false;
 return true;
}
inline bool validUssd(std::string_view s){
 if(s.empty()||s.size()>80)return false;
 for(char c:s)if(!((c>='0'&&c<='9')||c=='*'||c=='#'))return false;
 return true;
}
inline bool parseAttempts(std::string_view s,int& pin,int& puk){
 constexpr std::string_view prefix="+SPIC:";
 if(s.substr(0,prefix.size())!=prefix)return false;
 s.remove_prefix(prefix.size());
 auto next=[&](int& n){while(!s.empty()&&s.front()==' ')s.remove_prefix(1);n=0;unsigned digits=0;
 while(!s.empty()&&s.front()>='0'&&s.front()<='9'){if(++digits>2)return false;n=n*10+s.front()-'0';s.remove_prefix(1);}return digits>0;};
 int x,y,z,w;if(!next(x)||s.empty()||s.front()!=',')return false;s.remove_prefix(1);
 if(!next(y)||s.empty()||s.front()!=',')return false;s.remove_prefix(1);
 if(!next(z)||s.empty()||s.front()!=',')return false;s.remove_prefix(1);
 if(!next(w))return false;
 while(!s.empty()&&s.front()==' ')s.remove_prefix(1);
 if(!s.empty()||x>10||y>20||z>10||w>20)return false;pin=x;puk=y;return true;
}
inline bool parseUssd(std::string_view s,int& mode,std::string& value){
 constexpr std::string_view prefix="+CUSD:";
 if(s.substr(0,prefix.size())!=prefix)return false;s.remove_prefix(prefix.size());
 while(!s.empty()&&s.front()==' ')s.remove_prefix(1);
 if(s.empty()||s.front()<'0'||s.front()>'5')return false;mode=s.front()-'0';s.remove_prefix(1);
 while(!s.empty()&&s.front()==' ')s.remove_prefix(1);value.clear();if(s.empty())return true;
 if(s.front()!=',')return false;s.remove_prefix(1);while(!s.empty()&&s.front()==' ')s.remove_prefix(1);
 if(s.empty()||s.front()!='"')return false;s.remove_prefix(1);auto end=s.find_last_of('"');if(end==std::string_view::npos||end>400)return false;
 value=std::string(s.substr(0,end));return true;
}
}
