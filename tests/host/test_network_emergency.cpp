#include "net/NetworkConfig.h"
#include "ui/EmergencyGesture.h"
#include <cstdio>
#include <cstdlib>
using namespace bothy;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"%d %s\n",__LINE__,#x);std::abort();}}while(0)
int main(){
 uint32_t v=0;
 CHECK(net::ipv4("192.168.2.1",v)&&v==0xc0a80201);
 for(const auto* s:{"01.2.3.4","256.0.0.1","1.2.3","1.2.3.4.5","1.2.3.-1","1.2.3.4 ",".1.2.3","1..2.3"})CHECK(!net::ipv4(s,v));
 net::IPv4Config ip{true,"192.168.1.42","255.255.255.0","192.168.1.1","1.1.1.1","8.8.8.8"};
 CHECK(ip.valid());ip.mask="255.0.255.0";CHECK(!ip.valid());ip.mask="255.255.255.0";
 ip.gateway="192.168.2.1";CHECK(!ip.valid());ip.gateway="192.168.1.1";ip.address="192.168.1.255";CHECK(!ip.valid());ip.manual=false;CHECK(ip.valid());
 CHECK(net::validNtpServer("pool.ntp.org"));CHECK(net::validNtpServer("10.0.0.1"));CHECK(net::validNtpServer("ntp"));
 for(const auto* s:{"http://test","host:123","-host","test.-host","test..foo","1.2.3.999","127.0.0.1","224.0.0.1","foo\n",""})CHECK(!net::validNtpServer(s));
 CHECK(net::validEmergencyContact("+390000000001"));
 for(const auto* s:{"112","911","000","*123#","123456;AT","123456\r","++123456","1+234567","1234567890123456"})CHECK(!net::validEmergencyContact(s));
 ui::EmergencyPresses p;
 for(int i=0;i<4;++i)CHECK(!p.press(100+i*200));CHECK(p.press(900));CHECK(!p.press(1000));
 p.reset();for(int i=0;i<4;++i)CHECK(!p.press(i*200));CHECK(!p.press(1300));
 p.reset();for(int i=0;i<4;++i)CHECK(!p.press(0xffffff00u+i*200u));CHECK(p.press(0xffffff00u+800u));
 ui::EmergencySlide s;
 s.start(25,27,216,54);CHECK(s.move(100,27,216,54));CHECK(s.release(205,27,216,54));
 s.start(205,27,216,54);CHECK(!s.release(205,27,216,54));
 s.start(25,27,216,54);CHECK(!s.release(205,27,216,54)); // teleport
 s.start(25,27,216,54);CHECK(s.move(110,27,216,54));CHECK(!s.move(150,55,216,54));CHECK(!s.release(205,27,216,54));
 s.start(25,27,216,54);CHECK(s.move(110,27,216,54));CHECK(!s.release(110,27,216,54));
 std::puts("Network settings validation and emergency gesture tests passed");
}
