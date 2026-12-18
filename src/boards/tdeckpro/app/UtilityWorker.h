#pragma once
#include <string>
#include "ui/UtilityCore.h"
#include "ui/DataUsage.h"
namespace bothy::fw::utilityworker {
enum class Mode{Play,Stream,Record,Fetch,Copy,AlarmPlay};
bool start(Mode,const std::string&,const std::string& dest={});
void stop();void stopNormal();bool alarmPlaying();uint32_t lastAudioProgress();void stopNetwork();void stopAudio();void stopRecording();
int status(); // 0 idle, 1 running, 2 done, -1 failed
std::string result();
utility::StreamInfo streamInfo();
void resetStream();
utility::Error error();
bool networkActive();
}
