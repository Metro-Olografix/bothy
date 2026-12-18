#pragma once
#include "UtilityCore.h"
namespace bothy::utility {
// Legacy records: YYYY-MM-DD|title. Linked tasks use a distinct prefix;
// completion belongs to the event, never a separate, divergent task record.
struct CalendarEvent {
 std::string date,title;
 unsigned task=0; // 0 ordinary event, 1 open task, 2 completed task
};
inline CalendarEvent calendarEvent(const std::string& line){
 CalendarEvent e; size_t at=0;
 if(line.rfind("@1|",0)==0){
  if(line.size()<6||line[4]!='|'||(line[3]!='1'&&line[3]!='2'))return {};
  e.task=line[3]-'0';at=5;
 }
 if(line.size()<at+11||line[at+4]!='-'||line[at+7]!='-'||line[at+10]!='|')return {};
 for(unsigned i:{0u,1u,2u,3u,5u,6u,8u,9u})if(line[at+i]<'0'||line[at+i]>'9')return {};
 e.date=line.substr(at,10);int y=std::atoi(e.date.c_str()),m=std::atoi(e.date.c_str()+5),d=std::atoi(e.date.c_str()+8);
 if(y<1||d<1||d>days(y,m))return {};
 e.title=line.substr(at+11);if(e.title.empty())return {};return e;
}
inline std::string calendarRecord(const CalendarEvent& e){
 return (e.task?"@1|"+std::to_string(e.task)+"|":"")+e.date+"|"+e.title;
}
}
