#include "../../src/ui/BtFileCodec.h"
#include "check.h"
using namespace bothy::bt;
TEST(file_transfer){
 CHECK(safeName("file.txt"));for(const auto* n:{"../file","/tmp/x",".hidden","a..b","a/b","a\\b","a b",""})CHECK(!safeName(n));
 std::string data;for(int i=0;i<4096;++i)data+=char(i%256);
 for(unsigned mtu:{19u,64u,120u}){
  auto queue=frames("hello.bin",data,mtu);CHECK(queue.size()>3);
  FileTransfer r;for(auto& f:queue){CHECK(f.size()<=mtu);CHECK(r.accept(f));}
  CHECK(r.ready&&r.data==data&&r.name=="hello.bin");
  CHECK(!r.accept(queue[0]));r.clear();CHECK(!r.ready&&r.data.empty());
  CHECK(r.accept(queue[0]));CHECK(!r.accept(queue.back()));CHECK(!r.ready);
 }
 CHECK(frames("x",data+"x",120).empty());
 CHECK(frames("../x","ok",120).empty());
 FileTransfer r;CHECK(!r.accept(std::string{char(2),char(0),char(32)}+"x"));CHECK(!r.accept(std::string(1,3)+"spam"));
 for(unsigned i=0;i<5000;i++){std::string random;unsigned x=i*2654435761u;for(unsigned j=0;j<i%129;j++){x=x*1664525u+1013904223u;random+=char(x>>24);}r.accept(random);CHECK(r.data.size()<=fileLimit);}
}
int main(){return bothy_test::runAll();}
