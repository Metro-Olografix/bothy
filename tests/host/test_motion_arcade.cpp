#include "../../src/motion/MotionPolicy.h"
#include "../../src/games/Arcade.h"
#include "check.h"
#include "../../src/ui/UsbConfiguration.h"
#include "../../src/ui/EspNowChat.h"
using namespace bothy;
TEST(motion_arcade){
 motion::MotionWake w;CHECK(!w.sample(0,0,4096));for(int i=1;i<200;++i)CHECK(!w.sample(i%31-15,i%37-18,4096));CHECK(w.sample(600,0,4060));CHECK(!w.sample(601,0,4060));w.reset();CHECK(!w.sample(0,0,4096));bool raised=false;for(int i=1;i<18;++i)raised|=w.sample(i*40,0,4096);CHECK(raised);
 motion::FallDetector d;
 for(unsigned i=0;i<100;i++)CHECK(!d.sample(0,0,1,i*20));
 for(unsigned i=100;i<104;i++)CHECK(!d.sample(0,0,.2f,i*20));
 CHECK(!d.sample(0,0,3.2f,2080));
 int falls=0;for(unsigned i=105;i<210;i++)falls+=d.sample(0,0,1,i*20);CHECK(falls==1);
 for(unsigned i=210;i<400;i++)CHECK(!d.sample(0,0,1,i*20));
 d.reset();CHECK(!d.sample(0,0,4,0));for(unsigned i=1;i<200;i++)CHECK(!d.sample(0,0,1,i*20));
 d.reset();for(unsigned i=0;i<4;i++)CHECK(!d.sample(0,0,.2f,i*20));CHECK(!d.sample(0,0,4,5000));
 motion::Steps steps;steps.update(100);steps.update(103);CHECK(steps.total==3);steps.update(0);steps.update(4);CHECK(steps.total==7);steps.clear();CHECK(steps.total==0);
 motion::Countdown cd;cd.start(UINT32_MAX-4000);CHECK(cd.remaining(UINT32_MAX-4000)==10);CHECK(!cd.expired(5998));CHECK(cd.expired(5999));cd.cancel();CHECK(!cd.expired(100000));
 CHECK(motion::validLxmf("0123456789abcdef0123456789abcdef"));CHECK(!motion::validLxmf("0"));
 CHECK(motion::message("Name",{45.5,9.25,1760000000,true}).find("45.50000 9.25000")!=std::string::npos);CHECK(motion::message("Name",{}).find("No GPS")!=std::string::npos);
 games::Trail t;t.reset(1);t.food={9,10};t.tick();CHECK(t.length==4&&t.score==10);t.steer(-1,0);CHECK(t.nx==1);for(int i=0;i<20;i++)t.tick();CHECK(t.over);
 games::Trail instant;instant.reset(3);instant.food={0,0};CHECK(instant.turnNow(0,-1));CHECK(instant.body[0].x==8&&instant.body[0].y==9);CHECK(!instant.turnNow(0,1));CHECK(instant.turnNow(-1,0));CHECK(instant.body[0].x==7&&instant.body[0].y==9);
 ui::usbconfig::Session usb;model::Settings base;std::string hub;
 auto feed=[&](const std::string& str){for(char c:str)usb.feed(c,base);};
 usb.start(1);feed("BOTHY-CONFIG/1\ndevice_name=Field\nlxmf_name=Alias\nhub_host=hub.example.org\nhub_port=4242\nrrc_hub=0123456789abcdef0123456789abcdef\n.\n");
 CHECK(usb.phase==ui::usbconfig::Phase::Review&&base.display_name=="Bothy");
 auto copy=base;CHECK(usb.validate(copy,hub)&&copy.display_name=="Field"&&copy.nameFor(copy.lxmf_name)=="Alias"&&hub.size()==32);copy.display_name="New";CHECK(copy.nameFor(copy.lxmf_name)=="Alias");
 usb.start(0);feed("BOTHY-CONFIG/1\naudio_volume=35\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Review);
 {auto proposed=base;CHECK(usb.validate(proposed,hub)&&proposed.audio_volume==35&&base.audio_volume==100);}
 usb.start(0);feed("BOTHY-CONFIG/1\naudio_volume=101\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 usb.start(0);feed("BOTHY-CONFIG/1\nauto_lock_s=0\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 usb.start(0);feed("BOTHY-CONFIG/1\nhub_port=0\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 usb.start(0);feed("BOTHY-CONFIG/1\ndevice_name=A\ndevice_name=B\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 usb.start(0);feed("BOTHY-CONFIG/1\nwifi_ssid=one\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 usb.start(0);feed("BOTHY-CONFIG/1\nwifi_ssid=one\nwifi_password=12345678\n.\n");CHECK(usb.phase==ui::usbconfig::Phase::Review);usb.tick(120000);CHECK(usb.phase==ui::usbconfig::Phase::Expired&&usb.fields.empty());
 usb.start(0);feed(std::string(321,'X'));CHECK(usb.phase==ui::usbconfig::Phase::Invalid);
 std::array<uint8_t,16> key{};CHECK(espchat::key("0123456789abcdef0123456789abcdef",key));CHECK(key[0]==1&&key[15]==239);CHECK(!espchat::key("00000000000000000000000000000000",key));CHECK(!espchat::key("bad",key));
 games::Rebound b;b.reset();b.move(-999);CHECK(b.px==21);b.move(999);CHECK(b.px==175);b.launch();for(int i=0;i<500;i++){b.move(b.bx>b.px?15:-15);b.tick();}CHECK(b.score>=0);
 games::Stack hold;hold.reset(42);int initial=hold.kind,upcoming=hold.next;hold.hold();CHECK(hold.held==initial&&hold.kind==upcoming&&!hold.canHold);hold.hold();CHECK(hold.kind==upcoming);hold.drop(0);CHECK(hold.canHold);hold.hold();CHECK(hold.kind==initial);
 games::Stack s;s.reset(5);CHECK(s.fits(s.x,s.y,s.rot));for(int i=0;i<30&&!s.over;i++){s.turn(1,i*20);s.move((i%3)-1,0,i*20);s.drop(i*20);}CHECK(s.score>0);
 for(unsigned seed=1;seed<100;seed++){games::Stack x;x.reset(seed);for(int i=0;i<200&&!x.over;i++){x.turn(i%2?1:-1,i*500);x.move(int(i%3)-1,0,i*500);if(i%5==0)x.drop(i*500);else x.tick(i*500);}}
}
int main(){return bothy_test::runAll();}
