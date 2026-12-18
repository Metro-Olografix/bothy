#include "check.h"
#include "../../src/ui/UtilityCore.h"
#include "../../src/ui/ZipCore.h"
#include <random>
using namespace bothy::utility;
TEST(paths){
 CHECK(userPath("/"));CHECK(userPath("/Music/song.mp3"));CHECK(userPath("/Docs/é.txt"));
 for(auto p:{"","/bothy","/BOTHY/keys","/x/../bothy","/x//y","/x/","/x/./a","/x\\a","/x~1","/x. ","/bothy.","/x:foo","x","/x?"})CHECK(!userPath(p));
}
TEST(scientific){
 Calc c;double x=0;
 CHECK(c.evaluate("sin(30)+2^3",x));CHECK(std::abs(x-8.5)<1e-10);
 CHECK(c.evaluate("-2^2",x));CHECK_EQ(x,-4.0);CHECK(c.evaluate("2^-2",x));CHECK_EQ(x,0.25);
 CHECK(c.evaluate("2^3^2",x));CHECK_EQ(x,512.0);
 CHECK(c.evaluate("sqrt(81)+log(100)+ln(e)",x));CHECK(std::abs(x-12)<1e-10);
 for(auto s:{"","1/0","sqrt(-1)","1+","2 3","((((((((((((((((((((((((((((((1))))))))))))))))))))))))))))))","sin(2","nan","2^99999","-","."})CHECK(!c.evaluate(s,x));
}
TEST(gregorian){
 CHECK(leap(2000));CHECK(!leap(1900));CHECK(!leap(2100));CHECK_EQ(days(2028,2),29);CHECK_EQ(days(2027,2),28);
 CHECK_EQ(weekday(2026,12,18),5);CHECK_EQ(weekday(2000,1,1),6);CHECK_EQ(weekday(1,1,1),1);
}
TEST(pbm_bounds){
 unsigned w=0,h=0;std::vector<uint8_t> v;
 auto pic=std::string("P4\n# test\n8 1\n")+char(0x80);
 CHECK(pbm(pic,w,h,v));CHECK_EQ(w,8u);CHECK_EQ(h,1u);CHECK_EQ(v.size(),1u);
 CHECK(!pbm("P4\n999 999\nX",w,h,v));CHECK(!pbm("P4\n8 1\n",w,h,v));CHECK(!pbm(pic+"x",w,h,v));
}
TEST(feed_bounds){
 auto titles=feedTitles("<rss><channel><title>Channel</title><item><title><![CDATA[Article]]></title></item></channel></rss>");
 CHECK_EQ(titles.size(),2u);CHECK_EQ(titles[1],"Article");CHECK(feedTitles("<!DOCTYPE x><title>x</title>").empty());CHECK(feedTitles(std::string(65537,'a')).empty());
}
TEST(zip_valid){
 std::vector<uint8_t> b(30+5+3+46+5+22,0);
 auto put16=[&](size_t o,uint16_t n){b[o]=n;b[o+1]=n>>8;};auto put32=[&](size_t o,uint32_t n){put16(o,n);put16(o+2,n>>16);};
 put32(0,0x04034b50);put16(4,20);put32(18,3);put32(22,3);put16(26,5);std::memcpy(b.data()+30,"a.txtabc",8);
 unsigned c=38;put32(c,0x02014b50);put16(c+4,20);put16(c+6,20);put32(c+20,3);put32(c+24,3);put16(c+28,5);std::memcpy(b.data()+c+46,"a.txt",5);
 unsigned e=c+51;put32(e,0x06054b50);put16(e+8,1);put16(e+10,1);put32(e+12,51);put32(e+16,c);
 auto read=[&](uint32_t off,uint8_t* d,size_t n){if(off>b.size()||n>b.size()-off)return false;std::memcpy(d,b.data()+off,n);return true;};
 std::vector<ZipEntry> entries;CHECK(zipList(b.size(),read,entries));CHECK_EQ(entries.size(),1u);
 std::vector<uint8_t> packed;CHECK(zipData(b.size(),read,entries[0],packed));CHECK_EQ(std::string(packed.begin(),packed.end()),"abc");b[30]='x';CHECK(!zipData(b.size(),read,entries[0],packed));
}
TEST(feed_items){auto v=feedItems("<rss><item><title>A</title><description><![CDATA[<b>Hello</b>]]></description><link>https://example.test/</link></item></rss>");CHECK_EQ(v.size(),1u);CHECK_EQ(v[0].title,"A");CHECK(v[0].summary.find("Hello")!=std::string::npos);auto a=feedItems("<feed><entry><title>B</title><link href='https://example.test/'/><summary>World</summary></entry></feed>");CHECK_EQ(a.size(),1u);CHECK_EQ(a[0].link,"https://example.test/");}
TEST(zip_malformed){
 std::vector<ZipEntry> entries;std::mt19937 gen(45);
 for(unsigned i=0;i<2000;++i){std::vector<uint8_t> b(gen()%512);for(auto& x:b)x=gen();auto read=[&](uint32_t off,uint8_t* d,size_t n){if(off>b.size()||n>b.size()-off)return false;std::memcpy(d,b.data()+off,n);return true;};CHECK(!zipList(b.size(),read,entries));}
}
int main(){return bothy_test::runAll();}
