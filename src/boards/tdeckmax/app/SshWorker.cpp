#include "SshWorker.h"
#include <Arduino.h>
#include <atomic>
#include <mutex>
#include <memory>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <fcntl.h>
#include <mbedtls/base64.h>
#include <libssh2.h>
#include "app/PowerManager.h"
namespace bothy::fw::sshworker {
namespace {
using ssh::Phase;
std::atomic<Phase> phase{Phase::Idle};std::atomic<bool> cancel{false},working{false};
std::mutex guard;ssh::Transcript transcript;std::string fingerprint,input;
struct Job{ssh::Config c;std::string iface;};
void pause(){vTaskDelay(pdMS_TO_TICKS(30));}
bool before(uint32_t end){return !cancel&&int32_t(millis()-end)<0;}
int socketConnect(const Job& j){
 addrinfo hints{};hints.ai_socktype=SOCK_STREAM;hints.ai_family=AF_UNSPEC;addrinfo* list=nullptr;
 if(getaddrinfo(j.c.host.c_str(),std::to_string(j.c.port).c_str(),&hints,&list)!=0)return -1;
 int fd=-1;uint32_t end=millis()+15000;
 for(auto* a=list;a&&before(end);a=a->ai_next){
  fd=socket(a->ai_family,a->ai_socktype,a->ai_protocol);if(fd<0)continue;
  ifreq ifr{};strncpy(ifr.ifr_name,j.iface.c_str(),sizeof ifr.ifr_name-1);
  if(setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,&ifr,sizeof ifr)!=0||fcntl(fd,F_SETFL,O_NONBLOCK)<0){close(fd);fd=-1;continue;}
  if(connect(fd,a->ai_addr,a->ai_addrlen)==0)break;
  if(errno==EINPROGRESS){bool ok=false;while(before(end)){fd_set w;FD_ZERO(&w);FD_SET(fd,&w);timeval tv{0,100000};if(select(fd+1,nullptr,&w,nullptr,&tv)>0){int err=0;socklen_t len=sizeof err;ok=getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&len)==0&&err==0;break;}}if(ok)break;}
  close(fd);fd=-1;
 }
 freeaddrinfo(list);return fd;
}
template<class F> int retry(F f,uint32_t timeout=15000){
 uint32_t end=millis()+timeout;int rc=LIBSSH2_ERROR_EAGAIN;
 while(before(end)){rc=f();if(rc!=LIBSSH2_ERROR_EAGAIN)return rc;pause();}
 return LIBSSH2_ERROR_TIMEOUT;
}
Phase run(Job& j){
 int fd=socketConnect(j);if(fd<0)return Phase::Network;
 struct Socket{int fd;~Socket(){close(fd);}} socketGuard{fd};
 if(libssh2_init(0))return Phase::Memory;
 struct Library{~Library(){libssh2_exit();}} lib;
 auto* s=libssh2_session_init();if(!s)return Phase::Memory;
 struct Session{LIBSSH2_SESSION* s;int fd;~Session(){shutdown(fd,SHUT_RDWR);for(unsigned i=0;i<40;i++){if(libssh2_session_free(s)!=LIBSSH2_ERROR_EAGAIN)break;pause();}}} session{s,fd};
 libssh2_session_set_blocking(s,0);
 const struct{int kind;const char* algorithms;} methods[]={
 {LIBSSH2_METHOD_KEX,"ecdh-sha2-nistp256,ecdh-sha2-nistp384,diffie-hellman-group14-sha256,diffie-hellman-group16-sha512"},
 {LIBSSH2_METHOD_HOSTKEY,"ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,rsa-sha2-512,rsa-sha2-256"},
 {LIBSSH2_METHOD_CRYPT_CS,"aes256-ctr,aes128-ctr"},{LIBSSH2_METHOD_CRYPT_SC,"aes256-ctr,aes128-ctr"},
 {LIBSSH2_METHOD_MAC_CS,"hmac-sha2-256,hmac-sha2-512"},{LIBSSH2_METHOD_MAC_SC,"hmac-sha2-256,hmac-sha2-512"},
 {LIBSSH2_METHOD_COMP_CS,"none"},{LIBSSH2_METHOD_COMP_SC,"none"}};
 for(auto& m:methods)if(libssh2_session_method_pref(s,m.kind,m.algorithms))return Phase::Handshake;
 if(retry([&]{return libssh2_session_handshake(s,fd);})!=0)return Phase::Handshake;
 const char* hash=libssh2_hostkey_hash(s,LIBSSH2_HOSTKEY_HASH_SHA256);if(!hash)return Phase::HostKey;
 unsigned char encoded[48]{};size_t len=0;if(mbedtls_base64_encode(encoded,sizeof encoded,&len,(const unsigned char*)hash,32))return Phase::HostKey;
 std::string actual="SHA256:"+std::string((char*)encoded,len);while(!actual.empty()&&actual.back()=='=')actual.pop_back();
 {std::lock_guard<std::mutex> l(guard);fingerprint=actual;}
 if(actual!=j.c.fingerprint)return Phase::HostKey; // No password sent before verified pin.
 phase=Phase::Authenticating;
 int auth=retry([&]{return libssh2_userauth_password_ex(s,j.c.user.data(),j.c.user.size(),j.c.password.data(),j.c.password.size(),nullptr);});
 j.c.wipe();if(auth)return Phase::Auth;
 LIBSSH2_CHANNEL* ch=nullptr;
 auto deadline=millis()+15000;while(before(deadline)){ch=libssh2_channel_open_session(s);if(ch||libssh2_session_last_errno(s)!=LIBSSH2_ERROR_EAGAIN)break;pause();}
 if(!ch)return Phase::Channel;
 if(retry([&]{return libssh2_channel_request_pty_ex(ch,"dumb",4,nullptr,0,32,12,0,0);})||retry([&]{return libssh2_channel_shell(ch);}))return Phase::Channel;
 phase=Phase::Connected;
 std::string pending;
 while(!cancel&&!libssh2_channel_eof(ch)){
  if(pending.empty()){std::lock_guard<std::mutex> l(guard);pending.swap(input);}
  if(!pending.empty()){auto n=libssh2_channel_write(ch,pending.data(),pending.size());if(n>0)pending.erase(0,n);else if(n!=LIBSSH2_ERROR_EAGAIN&&n<0)break;}
  char b[512];bool error=false;
  for(int stream=0;stream<2;stream++){auto n=libssh2_channel_read_ex(ch,stream,b,sizeof b);if(n>0){std::lock_guard<std::mutex> l(guard);transcript.add(b,n);}else if(n<0&&n!=LIBSSH2_ERROR_EAGAIN)error=true;}
  if(error)break;pause();
 }
 if(!cancel)retry([&]{return libssh2_channel_close(ch);},1000);
 return Phase::Closed;
}
void task(void* ptr){std::unique_ptr<Job> j((Job*)ptr);auto result=run(*j);j->c.wipe();j.reset();{std::lock_guard<std::mutex> l(guard);input.clear();}pm::hold(pm::Hold::Ssh,false);phase=cancel?Phase::Closed:result;working=false;vTaskDelete(nullptr);}
}
bool start(ssh::Config& c,const char* iface){
 if(!c.valid()||!iface||!*iface||working.exchange(true))return false;
 auto* j=new(std::nothrow) Job{c,iface};if(!j){phase=Phase::Memory;working=false;return false;}c.wipe();
 {std::lock_guard<std::mutex> l(guard);transcript={};fingerprint.clear();input.clear();}
 cancel=false;phase=Phase::Connecting;pm::hold(pm::Hold::Ssh,true);
 if(xTaskCreate(task,"ssh-client",16384,j,1,nullptr)!=pdPASS){j->c.wipe();delete j;pm::hold(pm::Hold::Ssh,false);working=false;phase=Phase::Memory;return false;}return true;
}
void stop(){cancel=true;}
bool active(){return working;}
bool send(const std::string& data){if(phase!=Phase::Connected||data.size()>240)return false;std::lock_guard<std::mutex> l(guard);if(!input.empty())return false;input=data==std::string(1,char(3))?data:data+"\n";return true;}
ssh::Snapshot snapshot(){std::lock_guard<std::mutex> l(guard);return {phase.load(),transcript.text,fingerprint};}
}
