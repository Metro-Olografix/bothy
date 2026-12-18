#pragma once
#include <array>
#include <cstdint>
#include <cstring>
namespace bothy::games {
struct Score { uint32_t points=0; char initials[4]={'-','-','-',0}; };
struct HighScores {
    std::array<Score,10> entries{};
    static bool validInitials(const char* c) {
        if(!c||std::strlen(c)!=3)return false;
        for(int i=0;i<3;i++)if(!((c[i]>='A'&&c[i]<='Z')||(c[i]>='0'&&c[i]<='9')))return false;
        return true;
    }
    bool valid() const {
        uint32_t prev=UINT32_MAX;
        for(auto& e:entries){
            if(e.points>prev||e.initials[3]!=0)return false;
            if(e.points?(!validInitials(e.initials)&&std::memcmp(e.initials,"---",4)!=0):std::memcmp(e.initials,"---",4)!=0)return false;
            prev=e.points;
        }return true;
    }
    bool qualifies(uint32_t p)const{return p>0&&p>entries.back().points;}
    int pending()const{for(size_t i=0;i<entries.size();i++)if(entries[i].points&&std::memcmp(entries[i].initials,"---",4)==0)return int(i);return -1;}
    bool complete(size_t rank,const char* initials){
        if(rank>=entries.size()||!entries[rank].points||std::memcmp(entries[rank].initials,"---",4)||!validInitials(initials))return false;
        std::memcpy(entries[rank].initials,initials,4);return true;
    }
    bool insert(uint32_t p,const char* initials){
        if(!qualifies(p)||(!validInitials(initials)&&(!initials||std::strcmp(initials,"---"))))return false;
        size_t i=0;while(i<entries.size()&&entries[i].points>=p)++i;
        for(size_t j=entries.size()-1;j>i;--j)entries[j]=entries[j-1];
        entries[i].points=p;std::memcpy(entries[i].initials,initials,4);return true;
    }
};
}
