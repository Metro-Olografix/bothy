#pragma once
#include <string>
#include <vector>
#include <cstdint>
namespace bothy::bt {
struct Peer {std::string id,name;int rssi=0;bool bonded=false;};
struct Line {std::string text;bool outgoing=false;};
enum class Phase:uint8_t {Off,Starting,Discovering,Connecting,Pairing,Connected,Error};
struct Snapshot {
    uint32_t revision=0,incoming=0;bool quarantined=false,recoverable=false;uint8_t failure=0;int errorCode=0;uint32_t heapFree=0,heapLargest=0;Phase phase=Phase::Off;std::string peer;
    std::vector<Peer> nearby,bonds;std::vector<Line> lines;
    int32_t compare=-1;unsigned maxText=0;
    std::string fileName;unsigned fileSize=0;bool fileReady=false,fileSending=false;
};
}
