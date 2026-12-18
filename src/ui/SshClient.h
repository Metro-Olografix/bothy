#pragma once
#include <string>
#include <cstdint>
#include <algorithm>
namespace bothy::ssh {
enum class Phase:uint8_t{Idle,Waiting,Connecting,Authenticating,Connected,Closed,Invalid,Network,Memory,Handshake,HostKey,Auth,Channel};
struct Config{
 std::string host,user,password,fingerprint;uint16_t port=22;
 bool valid()const{
  if(host.empty()||host.size()>253||user.empty()||user.size()>64||password.size()>128||!port||fingerprint.size()!=50||fingerprint.rfind("SHA256:",0)!=0)return false;
  for(unsigned char c:host)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='-'||c==':'))return false;
  for(unsigned char c:user)if(c<33||c>126)return false;
  for(unsigned i=7;i<50;i++){auto c=fingerprint[i];if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='+'||c=='/'))return false;}
  return true;
 }
 void wipe(){volatile char* p=password.empty()?nullptr:&password[0];for(size_t i=0;i<password.size();++i)p[i]=0;password.clear();}
};
struct Snapshot{Phase phase=Phase::Idle;std::string output,fingerprint;};
inline bool busy(Phase p){return p==Phase::Waiting||p==Phase::Connecting||p==Phase::Authenticating||p==Phase::Connected;}
// Bounded transcript, with CSI/OSC/DCS escape removal across reads; no remote
// control codes are passed into LVGL or interpreted as local commands.
struct Transcript{
 std::string text;unsigned state=0;
 void add(const char* b,size_t n){
  for(size_t i=0;i<n;++i){unsigned char c=b[i];
   if(state==1){state=c=='['?2:(c==']'||c=='P'||c=='_'||c=='^')?3:0;continue;}
   if(state==2){if(c>=0x40&&c<=0x7e)state=0;continue;}
   if(state==3){if(c==7)state=0;else if(c==27)state=4;continue;}
   if(state==4){state=c=='\\'?0:3;continue;}
   if(c==27){state=1;continue;}
   if(c=='\n'||(c>=32&&c<=126))text.push_back(char(c));else if(c=='\t')text+=' ';else if(c==8&&!text.empty()&&text.back()!='\n')text.pop_back();
  }
  if(text.size()>4096)text.erase(0,text.size()-4096);
 }
};
}
