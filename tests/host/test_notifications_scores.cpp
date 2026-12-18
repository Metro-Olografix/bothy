#include "check.h"
#include "../../src/ui/Notifications.h"
#include "../../src/ui/WavFormat.h"
#include "../../src/games/HighScores.h"
#include <vector>
#include <set>
#include <random>
using namespace bothy;
TEST(defaults_and_parser){
    notify::Profiles p;CHECK(p.valid());
    std::set<std::string> tunes,buzz;
    for(unsigned i=0;i<notify::count;++i){
        notify::Melody m;notify::Vibration v;
        CHECK(notify::melody(notify::builtin(i),m));CHECK(m.total<=8000);
        CHECK(notify::vibration(notify::buzz(i),v));CHECK(v.total<=8000);
        tunes.insert(notify::builtin(i));buzz.insert(notify::buzz(i));
    }
    CHECK_EQ(tunes.size(),notify::count);CHECK_EQ(buzz.size(),notify::count);
    notify::Melody m;CHECK(notify::melody("A4/200 R/60 C#5/100",m));CHECK_EQ(m.notes[0].hz,440);CHECK_EQ(m.notes[1].hz,0);CHECK_EQ(m.total,360u);
    for(auto invalid:{"","C","C7/100","C4/0","C4/40000","A4/500x","R4/100","D#9/200","C4/1500 C4/1500 C4/1500 C4/1500 C4/1500 C4/1500"})CHECK(!notify::melody(invalid,m));
    notify::Vibration v;for(auto invalid:{"","20","60,","0,100","100,,100","99999","-100","100 100","1500,1500,1500,1500,1500,1500"})CHECK(!notify::vibration(invalid,v));
    std::mt19937 rng(43);
    for(int it=0;it<20000;++it){std::string s;for(unsigned i=0,n=rng()%145;i<n;++i)s+=char(32+rng()%95);if(notify::melody(s.c_str(),m)){CHECK(m.size>0&&m.size<=24&&m.total<=8000);}if(notify::vibration(s.c_str(),v)){CHECK(v.size>0&&v.size<=24&&v.total<=8000);}}
}
TEST(room_isolation_and_validation){
    notify::Profiles p;const std::string h1(32,'a'),h2(32,'b');auto a=notify::defaults(unsigned(notify::Event::Rrc));a.mode=0;
    CHECK(p.setRoom(h1,"#room",a));CHECK_EQ(p.get(notify::Event::Rrc,h1,"#room").mode,0);CHECK_EQ(p.get(notify::Event::Rrc,h2,"#room").mode,3);
    CHECK(!p.setRoom("bad","room",a));CHECK(!p.setRoom(h1,std::string(65,'x'),a));
    p.resetRoom(h1,"#room");CHECK_EQ(p.get(notify::Event::Rrc,h1,"#room").mode,3);
    for(unsigned i=0;i<notify::maxRooms;++i)CHECK(p.setRoom(h1,"room"+std::to_string(i),a));
    CHECK(!p.setRoom(h1,"overflow",a));CHECK(p.valid());
    auto& e=p.events[0];e.source=notify::Source::Composer;std::strcpy(e.tune,"C4/100");CHECK(p.valid());e.tune[0]='x';CHECK(!p.valid());
    CHECK(notify::wavName("tone-01.wav"));for(auto n:{"../x.wav","/x.wav","x.mp3","x.WAV","a..wav","x y.wav"})CHECK(!notify::wavName(n));
}
static std::vector<uint8_t> sampleWav(){
    std::vector<uint8_t> v(44+320);auto put16=[&](size_t o,uint16_t n){v[o]=n;v[o+1]=n>>8;};auto put32=[&](size_t o,uint32_t n){put16(o,n);put16(o+2,n>>16);};
    std::memcpy(v.data(),"RIFF",4);put32(4,v.size()-8);std::memcpy(v.data()+8,"WAVEfmt ",8);put32(16,16);put16(20,1);put16(22,1);put32(24,8000);put32(28,16000);put16(32,2);put16(34,16);std::memcpy(v.data()+36,"data",4);put32(40,320);return v;
}
TEST(wav_bounded_parser){
    notify::Wav w;
    auto parse=[&](const std::vector<uint8_t>& v){return notify::wavHeader(v.size(),[&](uint32_t at,uint8_t* d,size_t n){if(at>v.size()||n>v.size()-at)return false;std::memcpy(d,v.data()+at,n);return true;},w);};
    auto v=sampleWav();CHECK(parse(v));CHECK_EQ(w.offset,44u);CHECK_EQ(w.rate,8000u);CHECK_EQ(w.bytes,320u);
    for(size_t n=0;n<v.size();++n){auto cut=v;cut.resize(n);CHECK(!parse(cut));}
    auto bad=v;bad[20]=3;CHECK(!parse(bad));bad=v;bad[34]=8;CHECK(!parse(bad));bad=v;bad[43]=255;CHECK(!parse(bad));bad=v;bad[16]=255;CHECK(!parse(bad));
    std::mt19937 rng(91);for(int i=0;i<10000;++i){bad=v;bad[rng()%44]=uint8_t(rng());if(parse(bad))CHECK(w.offset<=bad.size()&&w.bytes<=bad.size()-w.offset);}
}
TEST(scores_persist_pending_order){
    games::HighScores a,b;CHECK(a.valid());CHECK(!a.qualifies(0));
    for(unsigned i=1;i<=10;++i)CHECK(a.insert(i*10,"ABC"));
    CHECK_EQ(a.entries[0].points,100u);CHECK_EQ(a.entries[9].points,10u);CHECK(!a.insert(10,"XYZ"));
    CHECK(a.insert(75,"---"));int rank=a.pending();CHECK(rank>=0);CHECK(a.valid());CHECK(b.pending()<0);
    games::HighScores loaded;std::memcpy(&loaded,&a,sizeof a);CHECK(loaded.valid());CHECK_EQ(loaded.pending(),rank);
    CHECK(!loaded.complete(rank,"a12"));CHECK(loaded.complete(rank,"A12"));CHECK(loaded.pending()<0);CHECK_EQ(std::string(loaded.entries[rank].initials),"A12");CHECK(loaded.valid());
    loaded.entries[1].points=UINT32_MAX;CHECK(!loaded.valid());
}
int main(){return bothy_test::runAll();}
