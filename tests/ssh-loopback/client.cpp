#include "app/SshWorker.h"
#include <iostream>
#include <thread>
#include <chrono>
#include <cassert>
using namespace bothy;
int main(int argc,char** argv){
 if(argc!=4)return 2;
 ssh::Config c;c.host="127.0.0.1";c.port=atoi(argv[1]);c.user="bothy-test";c.password="synthetic-test-password";c.fingerprint=argv[2];
 if(!fw::sshworker::start(c,"lo"))return 3;
 auto expected=std::string(argv[3]);
 for(int i=0;i<400;++i){
  auto s=fw::sshworker::snapshot();
  if(s.phase==ssh::Phase::HostKey){std::cout<<"Host key rejected, fingerprint "<<s.fingerprint<<"\n";return expected=="reject"?0:4;}
  if(s.phase==ssh::Phase::Connected&&s.output.find("bench-ready")!=std::string::npos){
   if(expected!="connect")return 5;
   assert(fw::sshworker::send("echo-test"));
   for(int j=0;j<100;j++){auto ss=fw::sshworker::snapshot();if(ss.output.find("bench-echo")!=std::string::npos){fw::sshworker::stop();while(fw::sshworker::active())std::this_thread::sleep_for(std::chrono::milliseconds(20));std::cout<<"Pinned host, password auth, PTY shell, TX/RX and cancel PASS\n";return 0;}std::this_thread::sleep_for(std::chrono::milliseconds(30));}
   return 6;
  }
  if(!fw::sshworker::active()){std::cerr<<"phase "<<int(s.phase)<<" fingerprint "<<s.fingerprint<<"\n";return 7;}
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
 }
 return 8;
}
