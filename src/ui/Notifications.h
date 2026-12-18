#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <cmath>
#include <cctype>
namespace bothy::notify {
enum class Event:uint8_t { Sms,Lxmf,Rrc,Bluetooth,IncomingCall,MissedCall,LowBattery,PublicWarning,Fall,DeliveryFailed,Charging,Count,Message=Lxmf };
constexpr unsigned count=unsigned(Event::Count), maxRooms=12;
enum class Source:uint8_t { Builtin,Composer,Wav };
struct Note {uint16_t hz=0,ms=0;};
struct Melody {std::array<Note,24> notes{};unsigned size=0,total=0;};
struct Vibration {std::array<uint16_t,24> ms{};unsigned size=0,total=0;};
inline bool seconds(const char*& p,unsigned& ms,unsigned lo,unsigned hi){
    ms=0;unsigned n=0;while(*p>='0'&&*p<='9'){if(++n>4)return false;ms=ms*10+unsigned(*p++-'0');}
    return n&&ms>=lo&&ms<=hi;
}
inline bool melody(const char* p,Melody& m){
    m={};if(!p)return false;
    while(*p){
        while(*p==' ')++p;if(!*p)break;
        if(m.size==m.notes.size())return false;
        int semitone=-1;
        switch(*p++){case 'C':semitone=0;break;case 'D':semitone=2;break;case 'E':semitone=4;break;case 'F':semitone=5;break;case 'G':semitone=7;break;case 'A':semitone=9;break;case 'B':semitone=11;break;case 'R':break;default:return false;}
        unsigned hz=0;
        if(semitone>=0){
            if(*p=='#'){++semitone;++p;}
            if(*p<'3'||*p>'6')return false;
            const int midi=12*(1+(*p++-'0'))+semitone;
            hz=unsigned(std::lround(440.0*std::pow(2.0,(midi-69)/12.0)));
        }
        if(*p!='/')return false;++p;
        unsigned ms;if(!seconds(p,ms,40,1500)||(*p&&*p!=' ')||m.total+ms>8000)return false;
        m.notes[m.size++]={uint16_t(hz),uint16_t(ms)};m.total+=ms;
    }return m.size>0;
}
inline bool vibration(const char* p,Vibration& v){
    v={};if(!p)return false;
    while(*p){
        if(v.size==v.ms.size())return false;
        unsigned ms;if(!seconds(p,ms,60,1500)||v.total+ms>8000)return false;
        v.ms[v.size++]=uint16_t(ms);v.total+=ms;
        if(!*p)break;if(*p++!=','||!*p)return false;
    }return v.size>0;
}
inline bool wavName(const char* p){
    if(!p)return false;const size_t n=std::strlen(p);if(n<5||n>40||std::strcmp(p+n-4,".wav"))return false;
    for(size_t i=0;i<n;++i){char c=p[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||(i==n-4&&c=='.')))return false;}return true;
}
struct Profile {
    uint8_t mode=3,preset=0,vibe=0; // bit 0 sound, bit 1 vibration; 0 = silent
    Source source=Source::Builtin;
    char tune[145]{},pattern[97]{},file[41]{};
    bool valid()const{
        if(mode>3||preset>=count||vibe>=count||unsigned(source)>unsigned(Source::Wav)||
           tune[sizeof tune-1]||pattern[sizeof pattern-1]||file[sizeof file-1])return false;
        Melody m;Vibration v;
        return (source!=Source::Composer||melody(tune,m))&&(source!=Source::Wav||wavName(file))&&(!pattern[0]||vibration(pattern,v));
    }
};
inline const char* builtin(unsigned i){
    static constexpr const char* t[count]={"C5/100 E5/160","G4/100 C5/100 G5/180","D5/120 R/80 A4/160","A4/80 E5/80 A5/160","E5/150 G5/150 E5/150 R/120 E5/150 G5/150 E5/150 R/700","G4/200 E4/300","C4/250 G3/400","A5/180 R/90 A5/180 R/90 F5/500","C5/170 D5/170 E5/380","E4/180 C4/180 G3/200","C4/90 G4/90 C5/180"};
    return t[i<count?i:0];
}
inline const char* buzz(unsigned i){
    static constexpr const char* v[count]={"140,100,140","240,120,90","90,80,240","80,80,80,80,180","350,150,350,700","300,100,100","500","650,150,650","220,100,220,100,500","400,160,100","100,80,100"};
    return v[i<count?i:0];
}
inline Profile defaults(unsigned i){Profile p;p.preset=p.vibe=uint8_t(i<count?i:0);return p;}
struct Room {char hub[33]{},name[65]{};Profile profile;};
inline bool validRoomKey(const char* h,const char* n){
    if(std::strlen(h)!=32||!std::strlen(n)||std::strlen(n)>64)return false;
    for(const char* p=h;*p;++p)if(!std::isxdigit(static_cast<unsigned char>(*p)))return false;
    for(const char* p=n;*p;++p)if(static_cast<unsigned char>(*p)<32)return false;
    return true;
}
struct Profiles {
    uint32_t version=1;
    std::array<Profile,count> events{};
    std::array<Room,maxRooms> rooms{};
    Profiles(){for(unsigned i=0;i<count;++i)events[i]=defaults(i);}
    bool valid()const{
        if(version!=1)return false;
        for(const auto& p:events)if(!p.valid())return false;
        for(const auto& r:rooms)if(r.hub[32]||r.name[64]||((r.hub[0]||r.name[0])&&(!validRoomKey(r.hub,r.name)||!r.profile.valid())))return false;
        return true;
    }
    const Profile& get(Event e,const std::string& hub={},const std::string& room={})const{
        if(e==Event::Rrc&&!hub.empty()&&!room.empty())for(auto& r:rooms)if(hub==r.hub&&room==r.name)return r.profile;
        auto i=unsigned(e);return events[i<count?i:0];
    }
    bool setRoom(const std::string& hub,const std::string& name,const Profile& p){
        if(!validRoomKey(hub.c_str(),name.c_str())||!p.valid())return false;
        Room* slot=nullptr;for(auto& r:rooms){if(hub==r.hub&&name==r.name){slot=&r;break;}if(!r.hub[0]&&!slot)slot=&r;}
        if(!slot)return false;*slot={};std::memcpy(slot->hub,hub.c_str(),hub.size()+1);std::memcpy(slot->name,name.c_str(),name.size()+1);slot->profile=p;return true;
    }
    void resetRoom(const std::string& hub,const std::string& name){for(auto& r:rooms)if(hub==r.hub&&name==r.name)r={};}
};
}
