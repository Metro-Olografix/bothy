#include "ui/AlarmClock.h"
#include "ui/SshClient.h"
#include "ui/DisplayPolarity.h"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
using namespace bothy;
int main(){
 setenv("TZ","CET-1CEST,M3.5.0,M10.5.0/3",1);tzset();
 time_t now=1797570000;tm t{};localtime_r(&now,&t);
 alarm::Book b;alarm::Entry e;e.used=e.enabled=1;e.hour=t.tm_hour;e.minute=(t.tm_min+1)%60;if(t.tm_min==59)e.hour=(e.hour+1)%24;
 assert(b.save(0,e,now)&&b.valid());auto due=b.entries[0].next;
 assert(!b.poll(due-1));assert(b.poll(due));assert(b.ring()&&!b.entries[0].enabled);
 assert(b.dismiss(due,true));assert(b.entries[0].snooze==due+540);
 assert(!b.poll(due+540,1,0));assert(b.poll(due-300,1,1));assert(b.dismiss(due,false));assert(!b.ring());
 assert(b.erase(0));assert(b.save(0,e,now));assert(b.poll(b.entries[0].next));assert(b.dismiss(0,true)&&b.valid());assert(!b.poll(0,1,0));assert(b.poll(0,1,1));assert(b.dismiss(0,false));assert(b.erase(0));e.daily=1;assert(b.save(0,e,now));due=b.entries[0].next;assert(b.poll(due));assert(b.entries[0].next>due&&!alarm::sameDay(due,b.entries[0].next));assert(b.dismiss(due,false));
 assert(!b.save(1,e,0));e.hour=24;assert(!b.save(1,e,now));
 assert(alarm::audioPath("/Music/wake.MP3")&&alarm::audioPath("/wake.wav")&&!alarm::audioPath("/bothy/secret.wav")&&!alarm::audioPath("/../wake.wav"));
 assert(ui::physicalInk(true,false)==0&&ui::physicalInk(false,false)==1&&ui::physicalInk(true,true)==1&&ui::physicalInk(false,true)==0);
 ssh::Config cfg;cfg.host="host.example";cfg.user="test";cfg.password="secret";cfg.fingerprint="SHA256:"+std::string(43,'A');assert(cfg.valid());cfg.fingerprint.pop_back();assert(!cfg.valid());cfg.wipe();assert(cfg.password.empty());
 ssh::Transcript term;term.add("hello\033[",7);term.add("31mworld\033]0;remote",18);term.add("\a!\n",3);assert(term.text.find("remote")==std::string::npos);assert(term.text.find("helloworld")!=std::string::npos);std::string spam(9000,'A');term.add(spam.data(),spam.size());assert(term.text.size()==4096);
 std::cout<<"Alarm scheduler, snooze, path validation, polarity and SSH input checks passed\n";
}
