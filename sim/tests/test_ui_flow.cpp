#include "FakeBackend.h"
#include "ui/CalendarTasks.h"
#include "Shell.h"
#include "DisplayPolarity.h"
#include "Theme.h"
#include "Widgets.h"
#include "ClockSettings.h"
#include "PasscodePolicy.h"
#include "assets/assets.h"
#include <fstream>
#include "boards/tdeckpro/hal/KeyboardMap.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <set>
#include <vector>

using namespace bothy::ui;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while(0)
static lv_color_t pixels[240*320], buffer[240*320];
static uint32_t timestamp=0;
static lv_point_t touchPt{};
static bool touchDown=false;
static void pointerRead(lv_indev_drv_t*,lv_indev_data_t* data) {
    data->point=touchPt;
    data->state=touchDown?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
}
static void flush(lv_disp_drv_t* d, const lv_area_t* a, lv_color_t* color) {
    for(int y=a->y1; y<=a->y2; ++y) for(int x=a->x1; x<=a->x2; ++x)
        if (x>=0 && x<240 && y>=0 && y<320) {auto col=color[(y-a->y1)*(a->x2-a->x1+1)+x-a->x1];pixels[y*240+x]=displayInverted?(col.full?lv_color_black():lv_color_white()):col;}
    lv_disp_flush_ready(d);
}
static void tick() { for(int i=0;i<4;i++){ timestamp+=50; lv_tick_inc(50); shell::tick(timestamp); lv_timer_handler(); } }
static void singleSide(){shell::userInput();shell::sideButton();}
static void tapPoint(int x,int y) {
    touchPt={lv_coord_t(x),lv_coord_t(y)};
    touchDown=true; tick(); touchDown=false; tick();
}
static lv_obj_t* findLabel(lv_obj_t* root, const std::string& value) {
    if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return nullptr;
    if (lv_obj_check_type(root, &lv_label_class)) {
        const std::string label=lv_label_get_text(root);
        const std::string translated=TR(value.c_str());
        if(label==translated || label==value || (label.size()>translated.size()+2 && label.compare(label.size()-translated.size()-2, translated.size()+2,"  "+translated)==0)) return root;
    }
    for(uint32_t i=0;i<lv_obj_get_child_cnt(root);++i) if(auto* r=findLabel(lv_obj_get_child(root,i),value)) return r;
    return nullptr;
}
static lv_obj_t* findType(lv_obj_t* root,const lv_obj_class_t* type) {
    if (lv_obj_check_type(root,type)) return root;
    for(uint32_t i=0;i<lv_obj_get_child_cnt(root);++i) if(auto* r=findType(lv_obj_get_child(root,i),type)) return r;
    return nullptr;
}
static void click(const std::string& text) {
    auto* label=w::modalOpen()?findLabel(lv_layer_top(),text):findLabel(lv_scr_act(),text);
    if (!label) label=findLabel(lv_layer_top(),text);
    if (!label) std::fprintf(stderr,"Missing label: %s\n",text.c_str());
    CHECK(label);
    auto* obj=label;
    while(obj && !lv_obj_check_type(obj,&lv_btn_class)) obj=lv_obj_get_parent(obj);
    CHECK(obj); lv_event_send(obj,LV_EVENT_CLICKED,nullptr); tick();
}
static lv_obj_t* activeKeyboard() {
    auto* label=findLabel(lv_scr_act(),LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN);
    CHECK(label);
    auto* panel=lv_obj_get_parent(lv_obj_get_parent(label));
    auto* matrix=lv_obj_get_child(panel,1);
    CHECK(lv_obj_check_type(matrix,&lv_btnmatrix_class));
    return matrix;
}
static void collectAscii(std::set<char>& chars) {
    auto* matrix=activeKeyboard();
    const char** map=lv_btnmatrix_get_map(matrix);
    for (;**map;++map) {
        if (std::string(*map)==TR("Space")) chars.insert(' ');
        else if (std::strlen(*map)==1 && **map>=32 && **map<=126) chars.insert(**map);
    }
}
static void tapKeyboard(const char* key) {
    auto* label=findLabel(lv_scr_act(),LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN);
    CHECK(label);
    auto* panel=lv_obj_get_parent(lv_obj_get_parent(label));
    auto* matrix=lv_obj_get_child(panel,1);
    CHECK(lv_obj_check_type(matrix,&lv_btnmatrix_class));
    CHECK(lv_obj_get_height(panel)==156);
    lv_area_t coords{}; lv_obj_get_coords(panel,&coords);
    CHECK(coords.y1==164 && coords.y2==319);
    auto* m=reinterpret_cast<lv_btnmatrix_t*>(matrix);
    lv_obj_update_layout(matrix);
    for (uint16_t i=0;i<m->btn_cnt;++i) {
        const char* t=lv_btnmatrix_get_btn_text(matrix,i);
        if(t && std::string(t)==TR(key)) {
            lv_area_t a=m->button_areas[i], screen{};
            lv_obj_get_coords(matrix,&screen);
            tapPoint(screen.x1+(a.x1+a.x2)/2,screen.y1+(a.y1+a.y2)/2);
            return;
        }
    }
    std::fprintf(stderr,"Missing keyboard key %s\n",key);
    CHECK(false);
}
static void toggleKeyboard(bool full) {
    auto* label=findLabel(lv_scr_act(), full?LV_SYMBOL_KEYBOARD "  Keyboard " LV_SYMBOL_UP:
                                                    LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN);
    CHECK(label);
    lv_area_t c{}; lv_obj_get_coords(lv_obj_get_parent(label),&c);
    tapPoint((c.x1+c.x2)/2,(c.y1+c.y2)/2);
    CHECK(findLabel(lv_scr_act(), full?LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN:
                                                    LV_SYMBOL_KEYBOARD "  Keyboard " LV_SYMBOL_UP));
}
static void fill(const char* text) {
    auto* field=findType(lv_scr_act(),&lv_textarea_class);
    CHECK(field); lv_textarea_set_text(field,text);
}
static lv_obj_t* findField(lv_obj_t* root, const char* placeholder) {
    if (lv_obj_check_type(root,&lv_textarea_class) &&
        std::string(lv_textarea_get_placeholder_text(root)) == TR(placeholder)) return root;
    for (uint32_t i=0;i<lv_obj_get_child_cnt(root);++i)
        if (auto* result=findField(lv_obj_get_child(root,i),placeholder)) return result;
    return nullptr;
}
static void fillField(const char* placeholder,const char* text) {
    auto* field=findField(lv_scr_act(),placeholder);
    CHECK(field); lv_textarea_set_text(field,text);
}
static void snap(const char* name) {
    const char* dir=std::getenv("BOTHY_SNAP_DIR"); if(!dir) return;
    std::string path=std::string(dir)+"/"+name+".pgm";
    FILE* f=std::fopen(path.c_str(),"wb"); CHECK(f);
    std::fprintf(f,"P5\n240 320\n255\n");
    for(auto p:pixels) std::fputc(p.full?255:0,f);
    std::fclose(f);
}
int main() {
    using namespace bothy;
    CHECK(bothy_ink_assets_init());
    lv_init();
    static lv_disp_draw_buf_t draw; lv_disp_draw_buf_init(&draw,buffer,nullptr,240*320);
    static lv_disp_drv_t drv; lv_disp_drv_init(&drv);
    drv.hor_res=240; drv.ver_res=320; drv.draw_buf=&draw; drv.flush_cb=flush;
    auto* disp=lv_disp_drv_register(&drv);
    static lv_indev_drv_t ptr; lv_indev_drv_init(&ptr); ptr.type=LV_INDEV_TYPE_POINTER;
    ptr.read_cb=pointerRead; lv_indev_drv_register(&ptr);
    theme::init(disp); w::init();
    for(uint8_t pack=0;pack<theme::kFontPackCount;++pack)
      for(uint8_t size=0;size<theme::kFontSizeCount;++size)
       for(auto role:{theme::FontRole::Small,theme::FontRole::Body,theme::FontRole::Emphasis,theme::FontRole::Title})
        for(uint32_t cp:{0xE0,0xE8,0xE9,0xEC,0xF2,0xF9,0xE1,0xED,0xF3,0xFA,0xF1,0xFC,0xBF,0xA1,0xC1,0xC9,0xCD,0xD3,0xDA,0xD1,0xDC}){
            lv_font_glyph_dsc_t glyph{};
            CHECK(lv_font_get_glyph_dsc(theme::fontFor(pack,role,size),&glyph,cp,0));
            CHECK(!glyph.is_placeholder);
        }
    FakeBackend::Config config; config.cellular=true; config.emergency_call=true;
    if (const char* pack=std::getenv("BOTHY_FONT_PACK_TEST")) config.font_pack=uint8_t(std::atoi(pack));
    if (const char* size=std::getenv("BOTHY_FONT_SIZE_TEST")) config.font_size=uint8_t(std::atoi(size));
    if (const char* lang=std::getenv("BOTHY_LANGUAGE_TEST")) config.language=i18n::valid(uint8_t(std::atoi(lang)));
    FakeBackend backend(config, {});
    shell::Options options; options.start_locked=true; options.auto_lock=false;
    shell::start(backend,nullptr,{},options); tick();
    CHECK(bothy::security::validPasscode("long-example-123"));
    CHECK(bothy::security::validPasscode("528491"));
    CHECK(!bothy::security::validPasscode("12345"));
    CHECK(!bothy::security::validPasscode("111111"));
    CHECK(!bothy::security::validPasscode(" leading space"));
    CHECK(bothy::security::delayMs(1)==1000);
    CHECK(bothy::security::delayMs(UINT32_MAX)==300000);
    CHECK(bothy::security::waiting(5, UINT32_MAX-10, 1));
    shell::key(LV_KEY_ENTER); tick();
    snap("08-enroll");
    click("Emergency 112"); snap("09-emergency-confirm");
    for(const char* item:{"Cancel","Call 112"}){
        auto* label=findLabel(lv_layer_top(),item);CHECK(label);
        auto* btn=lv_obj_get_parent(label);lv_area_t a{};lv_obj_get_coords(btn,&a);
        CHECK(a.x1>=0 && a.x2<240 && a.y1>=0 && a.y2<320);
    }
    click("Cancel");
    CHECK(shell::model().call.state==model::CallState::Idle);
    fill("1234"); shell::key(LV_KEY_ENTER); tick();
    CHECK(backend.passcodeState()==PasscodeState::Missing);
    fill("528491"); shell::key(LV_KEY_ENTER); tick();
    fill("628491"); shell::key(LV_KEY_ENTER); tick();
    CHECK(backend.passcodeState()==PasscodeState::Missing);
    fill("528491"); shell::key(LV_KEY_ENTER); tick();
    fill("528491"); shell::key(LV_KEY_ENTER); tick();
    CHECK(backend.passcodeState()==PasscodeState::Enrolled);
    shell::model().settings.frontlight=2;
    shell::model().settings.kbd_backlight=true;
    CHECK(backend.effectiveFrontlight()==2 && backend.effectiveKeyboardLight());
    singleSide(); tick();
    CHECK(!backend.lightingAwake() && backend.effectiveFrontlight()==0 && !backend.effectiveKeyboardLight());
    CHECK(shell::model().settings.frontlight==2 && shell::model().settings.kbd_backlight);
    snap("00-home");
    singleSide(); tick();
    CHECK(backend.lightingAwake() && backend.effectiveFrontlight()==2 && backend.effectiveKeyboardLight());
    toggleKeyboard(true); snap("14-pin-full-keyboard");
    tapKeyboard("123");
    for (const char* k : {"5","2","8","4","9","2"}) tapKeyboard(k);
    CHECK(std::string(lv_textarea_get_text(findType(lv_scr_act(),&lv_textarea_class)))=="528492");
    singleSide(); tick();
    CHECK(!findType(lv_scr_act(),&lv_textarea_class));
    CHECK(!backend.lightingAwake());
    singleSide();tick();
    CHECK(std::string(lv_textarea_get_text(findType(lv_scr_act(),&lv_textarea_class))).empty());
    snap("10-unlock");
    shell::key(LV_KEY_ESC); tick();
    CHECK(!backend.lightingAwake());
    singleSide(); tick(); CHECK(backend.lightingAwake());
    for (int i=0;i<101;++i) tick();
    CHECK(!backend.lightingAwake());
    singleSide(); tick(); CHECK(backend.lightingAwake());
    click("Emergency 112");
    auto* confirmLabel=findLabel(lv_layer_top(),"Call 112");CHECK(confirmLabel);
    lv_area_t confirmArea{};lv_obj_get_coords(lv_obj_get_parent(confirmLabel),&confirmArea);
    tapPoint((confirmArea.x1+confirmArea.x2)/2,(confirmArea.y1+confirmArea.y2)/2);
    CHECK(shell::model().call.state==model::CallState::Dialing);
    CHECK(shell::model().call.number=="112");
    snap("11-emergency-dial");
    backend.hangUp(); tick();
    shell::key(LV_KEY_ENTER); tick();
    fill("528491"); shell::key(LV_KEY_ENTER); tick();
    CHECK(!findType(lv_scr_act(),&lv_textarea_class));

    // Geometry, with worst-case 100% and charging glyph, in all 36 font/locale combinations.
    {auto& st=shell::model().status;auto old=st;lv_obj_t* bar=nullptr;
     for(unsigned i=0;i<lv_obj_get_child_cnt(lv_layer_top());++i){auto* o=lv_obj_get_child(lv_layer_top(),i);if(lv_obj_get_width(o)==240&&lv_obj_get_height(o)==w::kBarH&&lv_obj_get_child_cnt(o)==3){bar=o;break;}}
     CHECK(bar);for(int battery:{-1,0,9,10,99,100})for(bool charging:{false,true}){
      st.battery_pct=battery;st.charging=charging;shell::settingsChanged();lv_obj_update_layout(bar);
      lv_area_t a{},b{},c{};lv_obj_get_coords(lv_obj_get_child(bar,0),&a);lv_obj_get_coords(lv_obj_get_child(bar,1),&b);lv_obj_get_coords(lv_obj_get_child(bar,2),&c);
      CHECK(a.x2+1<b.x1&&b.x2+1<c.x1&&c.x2<240);
     }st=old;shell::settingsChanged();tick();}
    snap("44-launcher");
    // Actual pointer input: every launcher tile is white at rest; a
    // held press visibly inverts the selected tile, not its neighbors.
    for(const char* app:{"Phone","Contacts","Messaging","Utilities","Media","Games","Tools","Settings"}) {
        auto* label=findLabel(lv_scr_act(),app);CHECK(label);
        auto* btn=lv_obj_get_parent(label);CHECK(lv_obj_check_type(btn,&lv_btn_class));
        lv_area_t b{};lv_obj_get_coords(btn,&b);
        CHECK(b.x1>=0 && b.x2<240 && b.y1>=0 && b.y2<320);
        CHECK(lv_color_to1(pixels[(b.y1+30)*240+b.x1+100])==1);
    }
    auto* label=findLabel(lv_scr_act(),"Messaging");CHECK(label);
    lv_area_t press{};lv_obj_get_coords(lv_obj_get_parent(label),&press);
    touchPt={lv_coord_t(press.x1+100),lv_coord_t(press.y1+30)};
    touchDown=true;tick();
    CHECK(lv_color_to1(pixels[(press.y1+30)*240+press.x1+100])==0);
    snap("31-launcher-pressed");
    touchDown=false;tick();
    CHECK(findLabel(lv_scr_act(),"SMS"));CHECK(findLabel(lv_scr_act(),"LoRa"));CHECK(findLabel(lv_scr_act(),"BT Chat"));CHECK(findLabel(lv_scr_act(),"ESP-NOW"));snap("70-messaging");
    const bool priorWifi=shell::model().settings.wifi_on;click("ESP-NOW");if(findLabel(lv_scr_act(),"Enable Wi-Fi"))click("Enable Wi-Fi");fill("0123456789abcdef0123456789abcdef");click("Join");CHECK(findLabel(lv_scr_act(),"Encrypted room"));fill("hello ESP");click("Send");CHECK(findLabel(lv_scr_act(),"hello ESP"));snap("77-espnow");shell::back();tick();CHECK(!backend.fakeEsp.active);shell::model().settings.wifi_on=priorWifi;shell::settingsChanged();tick();

    shell::openApp("settings");tick();click("Device & controls");click("USB Configuration");click("Start");click("Yes");
    backend.feedUsb("BOTHY-CONFIG/1\ndevice_name=USB-test\n.\n");tick();CHECK(findLabel(lv_scr_act(),"Review received configuration"));CHECK(shell::model().settings.display_name=="Bothy");snap("78-usb-review");click("Cancel");CHECK(shell::model().settings.display_name=="Bothy");
    click("Start");click("Yes");backend.feedUsb("BOTHY-CONFIG/1\ndevice_name=Bothy\n.\n");tick();click("Apply");CHECK(findLabel(lv_scr_act(),"Configuration apply requested."));
    shell::back();tick();shell::back();tick();shell::back();tick();click("Utilities");CHECK(!findLabel(lv_scr_act(),"Library"));CHECK(findLabel(lv_scr_act(),"Alarm"));CHECK(findLabel(lv_scr_act(),"Calculator"));CHECK(findLabel(lv_scr_act(),"Calendar"));CHECK(findLabel(lv_scr_act(),"Tasks"));snap("71-office");
    click("Calculator");fill("sin(30)+2^3");click("=");CHECK(findLabel(lv_scr_act(),"8.5"));snap("72-calculator");
    shell::back();tick();click("Tasks");click("New");fill("Test task");click("Save");CHECK(findLabel(lv_scr_act(),"Test task"));shell::back();tick();click("Tasks");CHECK(findLabel(lv_scr_act(),"Test task"));snap("73-tasks");
    shell::back();tick();click("Calendar");snap("74-calendar");click("1");fill("Linked event");auto* flag=findType(lv_scr_act(),&lv_checkbox_class);CHECK(flag);lv_obj_add_state(flag,LV_STATE_CHECKED);lv_event_send(flag,LV_EVENT_VALUE_CHANGED,nullptr);tick();click("Save");
    auto events=bothy::utility::lines(backend.utilityLoad("calendar"));CHECK(events.size()==1&&bothy::utility::calendarEvent(events.front()).task==1);shell::back();tick();click("Tasks");CHECK(findLabel(lv_scr_act(),"Linked event"));snap("v49-linked-task");auto* linkedLabel=findLabel(lv_scr_act(),"Linked event");CHECK(linkedLabel);
    auto* linkedParent=lv_obj_get_parent(linkedLabel);lv_obj_t* linkedCheck=nullptr;
    for(uint32_t i=0;i<lv_obj_get_child_cnt(linkedParent);++i){auto* child=lv_obj_get_child(linkedParent,i);if(lv_obj_check_type(child,&lv_checkbox_class)&&std::string(lv_checkbox_get_text(child)).find("-01")!=std::string::npos)linkedCheck=child;}
    CHECK(linkedCheck);lv_obj_add_state(linkedCheck,LV_STATE_CHECKED);lv_event_send(linkedCheck,LV_EVENT_VALUE_CHANGED,nullptr);tick();CHECK(bothy::utility::calendarEvent(bothy::utility::lines(backend.utilityLoad("calendar")).front()).task==2);
    shell::back();tick();click("Calendar");click("1");auto* storedFlag=findType(lv_scr_act(),&lv_checkbox_class);CHECK(storedFlag&&lv_obj_has_state(storedFlag,LV_STATE_CHECKED));lv_obj_clear_state(storedFlag,LV_STATE_CHECKED);lv_event_send(storedFlag,LV_EVENT_VALUE_CHANGED,nullptr);tick();click("Save");shell::back();tick();click("Tasks");CHECK(!findLabel(lv_scr_act(),"Linked event"));CHECK(bothy::utility::calendarEvent(bothy::utility::lines(backend.utilityLoad("calendar")).front()).title=="Linked event");shell::back();tick();shell::back();tick();
    click("Media");CHECK(findLabel(lv_scr_act(),"Player"));CHECK(findLabel(lv_scr_act(),"Stream"));CHECK(findLabel(lv_scr_act(),"Library"));CHECK(!findLabel(lv_scr_act(),"Notes"));snap("75-media");shell::back();tick();
    click("Tools");CHECK(findLabel(lv_scr_act(),"Files"));CHECK(findLabel(lv_scr_act(),"Steps"));CHECK(!findLabel(lv_scr_act(),"Navigation"));CHECK(findLabel(lv_scr_act(),"SSH"));CHECK(!findLabel(lv_scr_act(),"RSS"));snap("76-tools");click("SSH");CHECK(findLabel(lv_scr_act(),"SHA256 host key"));CHECK(findLabel(lv_scr_act(),"Password"));snap("v410-ssh");shell::back();tick();shell::back();tick();
    shell::openApp("alarm");tick();CHECK(findLabel(lv_scr_act(),"No alarms"));click("New");snap("v410-alarm-edit");click("Save");
    CHECK(backend.alarmBook.entries[0].used&&backend.alarmBook.entries[0].enabled);
    backend.alarmBook.entries[0].next=backend.now()-1;tick();CHECK(backend.alarmBook.ring());CHECK(findLabel(lv_scr_act(),"Snooze · 9 min"));snap("v410-alarm-ringing");
    click("Snooze · 9 min");CHECK(!backend.alarmBook.ring()&&backend.alarmBook.entries[0].snooze>backend.now());timestamp+=540000;tick();CHECK(backend.alarmBook.ring());click("Stop");CHECK(!backend.alarmBook.ring());CHECK(backend.eraseAlarm(0));shell::back();tick();
    shell::openApp("btchat");tick();if(findLabel(lv_scr_act(),"Start discovery"))click("Start discovery");tick();CHECK(findLabel(lv_scr_act(),"Bench peer"));click("Bench peer");CHECK(findLabel(lv_scr_act(),"543210"));click("Pair");CHECK(findLabel(lv_scr_act(),"Connected securely"));fill("hello");click("Send");CHECK(findLabel(lv_scr_act(),"hello"));shell::back();tick();CHECK(findLabel(lv_scr_act(),"Bench peer"));shell::back();tick();
    for(unsigned repeat=0;repeat<8;++repeat){shell::openApp("btchat");tick();CHECK(findLabel(lv_scr_act(),"BT Chat"));shell::back();tick();}
    // V4.7: privacy consent and missing card are different conditions.
    shell::model().settings.mic=false;shell::settingsChanged();
    backend.fixtureSd=false;shell::openApp("notes");tick();click("Voice notes");
    CHECK(findLabel(lv_scr_act(),"Microphone disabled in Privacy."));
    CHECK(!findLabel(lv_scr_act(),"Record"));click("Enable microphone");
    CHECK(w::modalOpen());click("Enable");tick();CHECK(backend.savedSettings().mic);
    CHECK(findLabel(lv_scr_act(),"Insert a microSD card to record voice notes."));
    CHECK(!findLabel(lv_scr_act(),"Record"));snap("v47-voice-no-sd");
    backend.fixtureSd=true;click("Retry");tick();CHECK(findLabel(lv_scr_act(),"Record"));
    shell::back();tick();shell::back();tick();
    shell::openApp("stream");tick();CHECK(findLabel(lv_scr_act(),"MP3 radio over Wi-Fi or LTE"));click("Add favorite");
    fill("https://example.net/live.mp3");click("Save favorite");tick();
    CHECK(backend.utilityLoad("stream")=="https://example.net/live.mp3\n");snap("v47-stream");click("https://example.net/live.mp3");CHECK(findLabel(lv_scr_act(),"Playing stream…"));CHECK(backend.streamInfo().title=="Bench track");for(int i=0;i<35;++i)tick();snap("v49-stream-icy");click("Stop");tick();
    shell::back();tick();
    shell::openApp("lxmf");tick();CHECK(findLabel(lv_scr_act(),"Announce"));CHECK(findLabel(lv_scr_act(),"Node"));
    click("Node");CHECK(findLabel(lv_scr_act(),"LXMF node"));shell::back();tick();tick();
    CHECK(findLabel(lv_scr_act(),"LoRa"));shell::openApp("sms");tick();
    CHECK(findLabel(lv_scr_act(),"SMS")&&!findLabel(lv_scr_act(),"Announce"));
    shell::openApp("settings"); tick();
    snap("02-settings");
    backend.dataUsage.update({1024,2048},202612);click("Connections");click("Mobile network");click("Data usage");CHECK(findLabel(lv_scr_act(),"Lifetime"));CHECK(findLabel(lv_scr_act(),"Current month"));CHECK(findLabel(lv_scr_act(),"Since reset"));snap("v49-data-usage");click("Reset counter");click("Reset");CHECK(backend.dataUsage.trip.total()==0&&backend.dataUsage.lifetime.total()==3072);shell::back();tick();shell::back();tick();shell::back();tick();

    click("Mute");CHECK(backend.savedSettings().mute_audio);
    click("Unmute");CHECK(!backend.savedSettings().mute_audio);
    tapPoint(120,11);CHECK(w::modalOpen());CHECK(findLabel(lv_layer_top(),"Quick controls"));snap("57-quick-controls");
    CHECK(findLabel(lv_layer_top(),"100%"));
    click("\xee\x85\x82");CHECK(backend.savedSettings().audio_volume==90);CHECK(findLabel(lv_layer_top(),"90%"));
    click("\xee\x85\x81");CHECK(backend.savedSettings().audio_volume==100);
    click("Audio");CHECK(backend.savedSettings().mute_audio);
    click("\xee\x85\x82");CHECK(backend.savedSettings().audio_volume==90);CHECK(backend.savedSettings().mute_audio);
    click("Audio");CHECK(!backend.savedSettings().mute_audio);
    click("\xee\x85\x81");CHECK(backend.savedSettings().audio_volume==100);
    click("LoRa");CHECK(!backend.savedSettings().lora_power);CHECK(w::modalOpen());
    click("LoRa");CHECK(backend.savedSettings().lora_power);
    const auto initialLight=backend.savedSettings().frontlight;
    if(initialLight<3){click("\xee\x85\x83");CHECK(backend.savedSettings().frontlight==initialLight+1);click("\xee\x85\x84");}
    else{click("\xee\x85\x84");CHECK(backend.savedSettings().frontlight==initialLight-1);click("\xee\x85\x83");}
    CHECK(backend.savedSettings().frontlight==initialLight);
    const auto initialKbd=backend.savedSettings().kbd_backlight;click("Keyboard");CHECK(backend.savedSettings().kbd_backlight!=initialKbd);click("Keyboard");CHECK(backend.savedSettings().kbd_backlight==initialKbd);
    click("Invert");CHECK(backend.savedSettings().display_inverted&&displayInverted);snap("v410-inverted-controls");click("Invert");CHECK(!displayInverted);
    click("Close");CHECK(!w::modalOpen());
    CHECK(!findLabel(lv_scr_act(),"SIM"));click("Connections");CHECK(!findLabel(lv_scr_act(),"Reticulum over IP"));click("SIM");click("Refresh SIM information");CHECK(findLabel(lv_scr_act(),"Bench SIM"));snap("64-SIM");
    click("USSD services");fill("*123#");click("Send");CHECK(findLabel(lv_scr_act(),"Bench USSD reply"));snap("65-USSD");click("Cancel USSD");
    shell::back();tick();shell::back();tick();
    click("Alerts & SOS");click("Notifications");snap("58-notifications");
    click("Calls & messages");click("SMS");snap("59-sms-alert");
    click("Alert mode");click("Sound only");CHECK(backend.notificationProfiles().get(bothy::notify::Event::Sms).mode==1);
    click("Melody composer");snap("60-melody-composer");click("Clear");shell::key('1');tick();shell::key('2');tick();CHECK(std::string(lv_textarea_get_text(findType(lv_scr_act(),&lv_textarea_class)))=="C4/250 D4/250");click("Undo");fill("C4/100 D4/200 R/100");click("Save");
    CHECK(backend.notificationProfiles().get(bothy::notify::Event::Sms).source==bothy::notify::Source::Composer);
    click("Vibration composer");snap("61-vibration-composer");click("Clear");click("Pulse");click("Pause");CHECK(std::string(lv_textarea_get_text(findType(lv_scr_act(),&lv_textarea_class)))=="250,250");fill("100,200,300");click("Save");
    CHECK(std::string(backend.notificationProfiles().get(bothy::notify::Event::Sms).pattern)=="100,200,300");
    shell::back();tick();shell::back();tick();shell::back();tick();shell::back();tick();

    click("Language"); snap("54-language");
    const auto targetLanguage=i18n::valid((static_cast<uint8_t>(config.language)+1)%3);
    click(i18n::name(targetLanguage));
    CHECK(i18n::current()==targetLanguage&&backend.savedSettings().language==targetLanguage);
    CHECK(findLabel(lv_scr_act(),TR("Language")));
    CHECK(std::string(lv_label_get_text(findLabel(lv_scr_act(),TR("Language"))))==TR("Language"));
    snap("55-language-switched");
    click(i18n::name(config.language));
    CHECK(i18n::current()==config.language&&backend.savedSettings().language==config.language);
    shell::back();tick();

    for(const char* item:{"Display & fonts","Device & controls","Connections","Reticulum","Security & privacy","Alerts & SOS"}) {
        auto* target=findLabel(lv_scr_act(),item);CHECK(target);
        lv_area_t pos{};lv_obj_get_coords(target,&pos);
        CHECK(pos.y1>=22 && pos.y2<320);
    }
    click("Find"); fill(config.language==i18n::Language::Italian?"dimensione":config.language==i18n::Language::Spanish?"tamano":"font size"); tick(); snap("03-search");
    click("Text size"); CHECK(findLabel(lv_scr_act(),"Standard"));
    shell::back(); tick(); shell::back(); tick();

    click("Device & controls");click("Show shortcuts");CHECK(!backend.savedSettings().show_shortcuts);click("Show shortcuts");CHECK(backend.savedSettings().show_shortcuts);click("Date & time");
    snap("04-clock");
    click("Network time (NTP)");
    CHECK(shell::model().settings.ntp_enabled);
    click("Automatic NTP");CHECK(!backend.savedSettings().ntp_enabled);
    click("Automatic NTP");CHECK(backend.savedSettings().ntp_enabled);
    click("NTP server");fill("time.example.net");click("Save");
    CHECK(backend.savedSettings().ntp_server=="time.example.net");
    snap("40-ntp");
    shell::back();tick();
    click("Set date & time");
    snap("13-date-input");
    auto* date_field=findType(lv_scr_act(),&lv_textarea_class);
    auto* date_pad=findType(lv_scr_act(),&lv_btnmatrix_class);
    CHECK(date_field && date_pad);
    auto pressDate = [&](const char* label) {
        for (uint16_t i=0;i<15;++i) {
            const char* text=lv_btnmatrix_get_btn_text(date_pad,i);
            if (text && std::string(text)==TR(label)) {
                lv_btnmatrix_set_selected_btn(date_pad,i);
                lv_event_send(date_pad,LV_EVENT_VALUE_CHANGED,nullptr);
                tick();
                return;
            }
        }
        CHECK(false);
    };
    pressDate("Clear");
    // Input zero through the same TCA8418 decoder used by firmware.
    using namespace bothy::hal::keymap;
    Decoder decoder;
    constexpr auto matrixEvent=[](int row,int col,bool pressed) {
        return uint8_t((pressed?0x80:0)|(row*kCols+kCols-col));
    };
    decoder.feed(matrixEvent(3,5,true));
    char zero=decoder.feed(matrixEvent(3,6,true));
    CHECK(zero=='0');
    // Firmware's unhandled ASCII keys reach LVGL's focused text field.
    CHECK(!shell::key(zero));
    lv_group_send_data(static_cast<lv_group_t*>(lv_obj_get_group(date_field)),zero);
    decoder.feed(matrixEvent(3,5,false));
    CHECK(std::string(lv_textarea_get_text(date_field))=="0");
    pressDate("0");
    CHECK(std::string(lv_textarea_get_text(date_field))=="00");
    pressDate("Del");
    CHECK(std::string(lv_textarea_get_text(date_field))=="0");
    pressDate("Clear");
    for (const char* k : {"2","0","2","6","-","0","2","-","3","0","Space","1","2",":","0","0"}) pressDate(k);
    CHECK(std::string(lv_textarea_get_text(date_field))=="2026-02-30 12:00");
    click("Save");
    CHECK(findType(lv_scr_act(),&lv_textarea_class));
    // Toast is nonmodal; correct the same field.
    fill("2026-12-16 14:25");
    click("Save");
    CHECK(clock::formatLocal(shell::now()).substr(0,16)=="2026-12-16 14:25");
    CHECK(findLabel(lv_scr_act(),"Date & time"));
    click("Time zone");
    click("London");
    CHECK(shell::model().settings.timezone_idx==9);
    CHECK(clock::formatLocal(shell::now()).substr(0,16)=="2026-12-16 13:25");
    shell::back(); tick();
    // Hardware key and haptics configuration, emergency contact editor.
    click("Keys");
    CHECK(shell::model().settings.touch_feedback);
    click("Key feedback");CHECK(!backend.savedSettings().touch_feedback);
    click("Key feedback");CHECK(backend.savedSettings().touch_feedback);
    click("Side button");click("Home / apps");CHECK(backend.savedSettings().side_action==1);
    click("Side button");click("Lock / PIN");CHECK(backend.savedSettings().side_action==0);
    snap("41-keys");shell::back();tick();shell::back();tick();
    click("Alerts & SOS");click("Emergency");click("Emergency contact");fill("12345");click("Save");
    CHECK(backend.savedSettings().emergency_contact.empty());
    fill("+390000000001");click("Save");CHECK(backend.savedSettings().emergency_contact=="+390000000001");
    shell::back();tick();
    shell::back();tick();
    // Per-network static IP and DHCP: test UI and model, not actual Wi-Fi.
    shell::model().settings.wifi_networks={{"Casa","testpassword",{}}};
    shell::settingsChanged();tick();
    click("Connections");click("Wi-Fi");click("Casa");click("IP settings");click("Static IPv4");
    const char* ipNames[]={"IP address","Subnet mask","Gateway","DNS 1","DNS 2 (optional)"};
    const char* ipValues[]={"192.168.10.5","255.255.255.0","192.168.10.1","192.168.10.1",""};
    for(int i=0;i<5;++i)fillField(ipNames[i],ipValues[i]);
    click("Save");CHECK(backend.savedSettings().wifi_networks[0].ip.manual);
    CHECK(backend.savedSettings().wifi_networks[0].ip.address=="192.168.10.5");
    snap("42-wifi-ip");
    shell::model().settings.wifi_on=true;shell::settingsChanged();
    for(int i=0;i<20;++i)tick();
    CHECK(shell::model().status.wifi==model::WifiState::Connected);
    CHECK(shell::model().status.wifi_ip=="192.168.10.5" && shell::model().status.ntp_synced);
    click("DHCP");CHECK(!backend.savedSettings().wifi_networks[0].ip.manual);
    for(int i=0;i<20;++i)tick();
    CHECK(shell::model().status.wifi_ip=="192.168.10.100" && shell::model().status.ntp_synced);
    shell::model().settings.ntp_enabled=false;shell::settingsChanged();tick();
    CHECK(!shell::model().status.ntp_running&&!shell::model().status.ntp_synced);
    shell::model().settings.ntp_enabled=true;shell::model().settings.wifi_on=false;shell::settingsChanged();tick();
    shell::back();tick();shell::back();tick();shell::back();tick();
    click("Display & fonts");
    shell::model().settings.kbd_backlight=false;
    click("Keyboard light");
    CHECK(shell::model().settings.kbd_backlight);
    CHECK(findLabel(lv_scr_act(),"On"));
    for (int i=0;i<30;++i) tick();
    snap("05-display");
    CHECK(theme::selectedFontPack()==config.font_pack);
    CHECK(theme::selectedFontSize()==config.font_size);
    click("Text size"); snap("30-size-picker");
    for(uint8_t z=0;z<theme::kFontSizeCount;++z) {
        click(theme::fontSizeName(z));
        CHECK(theme::selectedFontSize()==z && backend.savedSettings().font_size==z);
        CHECK(theme::kFontBody->dsc==theme::fontFor(config.font_pack,theme::FontRole::Body,z)->dsc);
    }
    click(theme::fontSizeName(config.font_size)); shell::back(); tick();
    click("Font family");
    snap("26-font-picker");
    for(uint8_t i=0;i<theme::kFontPackCount;++i) {
        click(theme::fontPackName(i));
        CHECK(theme::selectedFontPack()==i);
        CHECK(shell::model().settings.font_pack==i && backend.savedSettings().font_pack==i);
        CHECK(theme::kFontBody->dsc==theme::fontFor(i,theme::FontRole::Body,config.font_size)->dsc);
        CHECK(theme::kFontSmall->dsc==theme::fontFor(i,theme::FontRole::Small,config.font_size)->dsc);
    }
    click(theme::fontPackName(config.font_pack));
    shell::back(); tick();
    click("Wallpaper");
    snap("27-wallpaper-gallery");
    const lv_img_dsc_t* builtinArts[]={&img_bothy_radio_dish,&img_bothy_cyberdeck};
    const char* builtinNames[]={"Radio dish","Cyberdeck"};
    for (uint8_t i=0;i<2;++i) {
        click(builtinNames[i]);
        CHECK(shell::model().settings.builtin_wallpaper==i+1);
        CHECK(backend.savedSettings().builtin_wallpaper==i+1);
        singleSide();tick();
        auto* img=findType(lv_scr_act(),&lv_img_class);
        CHECK(img && lv_img_get_src(img)==builtinArts[i]);
        CHECK(lv_obj_get_width(img)==240 && lv_obj_get_height(img)==161);
        snap(i==0?"28-night-relay":"29-eclipse-station");
        singleSide();tick();fill("528491");shell::key(LV_KEY_ENTER);tick();
        shell::openApp("settings");tick();click("Display & fonts");click("Wallpaper");
    }
    click("Bothy original");
    CHECK(backend.savedSettings().builtin_wallpaper==0);

    click("Import from SD");
    click("Import");
    CHECK(shell::model().settings.custom_wallpaper && backend.lockWallpaper());
    if (const char* path=std::getenv("BOTHY_WALLPAPER_TEST")) {
        std::ifstream input(path,std::ios::binary);
        std::array<uint8_t,wallpaper::fileSize> raw{};
        wallpaper::Pixels decoded{};
        input.read(reinterpret_cast<char*>(raw.data()),raw.size());
        CHECK(input && input.peek()==std::char_traits<char>::eof());
        CHECK(wallpaper::decode(raw.data(),raw.size(),decoded));
        backend.setTestWallpaper(decoded);
    }
    singleSide(); tick();
    CHECK(!backend.lightingAwake());
    // Verify every visible artwork pixel, including palette and row orientation.
    const auto& art=*backend.lockWallpaper();
    for (size_t y=117;y<=257;++y)
        for (size_t x=0;x<240;++x)
            CHECK(lv_color_to1(pixels[y*240+x]) ==
                  ((art[8+y*wallpaper::pitch+x/8] & (0x80>>(x%8))) ? 0 : 1));
    CHECK(findLabel(lv_scr_act(),"Unlock"));
    snap("24-custom-wallpaper");
    singleSide(); tick(); fill("528491"); shell::key(LV_KEY_ENTER); tick();
    shell::openApp("settings"); tick();  click("Display & fonts");
    click("Wallpaper"); click("Bothy original");
    CHECK(!shell::model().settings.custom_wallpaper && !backend.lockWallpaper());
    singleSide(); tick(); CHECK(!backend.lightingAwake());
    auto* restored=findType(lv_scr_act(),&lv_img_class);
    CHECK(restored && lv_img_get_src(restored)==&img_bothy_house);
    CHECK(lv_obj_get_width(restored)==192 && lv_obj_get_height(restored)==161);
    snap("25-restored-wallpaper");
    singleSide(); tick(); fill("528491"); shell::key(LV_KEY_ENTER); tick();
    shell::openApp("settings"); tick();  click("Display & fonts");

    shell::back(); tick();
    click("Security & privacy");click("Privacy");
    click("Radio silence");
    CHECK(shell::model().settings.radio_silence);
    CHECK(!shell::model().settings.modemOn());
    CHECK(!shell::model().settings.loraTransmits());
    CHECK(!shell::model().settings.wifiOn());
    click("Radio silence");
    CHECK(!shell::model().settings.radio_silence);
    shell::back(); tick();
    shell::back(); tick();
    shell::back(); tick();
    snap("01-launcher");
    shell::openApp("contacts"); tick();
    click("+ Add");
    auto* name=findField(lv_scr_act(),"Name"); CHECK(name);
    std::set<char> ascii;
    toggleKeyboard(true); snap("15-keyboard-abc"); collectAscii(ascii);
    tapKeyboard("Shift"); snap("16-keyboard-shift"); collectAscii(ascii); tapKeyboard("A");
    tapKeyboard("b"); tapKeyboard("123"); snap("17-keyboard-numbers"); collectAscii(ascii);
    tapKeyboard("0"); tapKeyboard("@"); tapKeyboard("#+="); snap("18-keyboard-symbols"); collectAscii(ascii);
    for (char c=32;c<=126;++c) CHECK(ascii.count(c));
    tapKeyboard("{"); tapKeyboard("}"); tapKeyboard("€");
    tapKeyboard("More"); snap("19-keyboard-more"); tapKeyboard("…");
    tapKeyboard("ABC"); tapKeyboard("àé"); snap("20-keyboard-accents"); tapKeyboard("è");
    tapKeyboard("ÀÉ"); snap("21-keyboard-accents-upper"); tapKeyboard("É");
    tapKeyboard("ABC"); tapKeyboard("Space");
    // Interleave the physical keyboard path without losing edit focus.
    CHECK(!shell::key('X'));
    lv_group_send_data(static_cast<lv_group_t*>(lv_obj_get_group(name)),'X');
    CHECK(std::string(lv_textarea_get_text(name))=="Ab0@{}€…èÉ X");
    tapKeyboard(LV_SYMBOL_LEFT); tapKeyboard(LV_SYMBOL_BACKSPACE);
    CHECK(std::string(lv_textarea_get_text(name))=="Ab0@{}€…èÉX");
    toggleKeyboard(false); snap("22-keyboard-minified");
    CHECK(std::string(lv_textarea_get_text(name))=="Ab0@{}€…èÉX");
    // Secure cleanup when switching away while the keyboard is open.
    toggleKeyboard(true); shell::openApp("rrc"); tick();
    CHECK(!findLabel(lv_scr_act(),LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN));
    snap("06-rrc");
    click("Connect by address");
    fill("1234");
    click("Connect");
    CHECK(shell::model().rrc.hub.empty());
    fill("0123456789abcdef0123456789abcdef");
    click("Connect");
    CHECK(shell::model().rrc.hub=="0123456789abcdef0123456789abcdef");
    uint32_t conv=0;
    for (const auto& c : shell::model().conversations) if (c.kind==model::Kind::Lxmf) { conv=c.id; break; }
    CHECK(conv);
    shell::openConversation(conv); tick();
    auto* compose=findField(lv_scr_act(),"Message"); CHECK(compose);
    toggleKeyboard(true); tapKeyboard("h"); tapKeyboard("i"); tapKeyboard("Enter"); tapKeyboard("àé"); tapKeyboard("à");
    CHECK(std::string(lv_textarea_get_text(compose))=="hi\nà");
    snap("23-keyboard-message");
    singleSide(); tick();
    CHECK(!backend.lightingAwake());
    CHECK(!findLabel(lv_scr_act(),LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN));
    CHECK(!findType(lv_scr_act(),&lv_textarea_class));
    singleSide(); tick(); fill("528491"); shell::key(LV_KEY_ENTER); tick();
    CHECK(backend.lightingAwake());
    shell::openApp("phone"); tick();
    for (int i=0;i<30;++i) tick();
    snap("07-phone");
    shell::openApp("settings"); tick();
     click("Security & privacy");click("Screen lock"); click("Change passcode");
    fillField("Current code","528491");
    fillField("New code (6+)","392581");
    fillField("Repeat new code","392581");
    click("Save");
    CHECK(backend.unlock("392581"));
    CHECK(!backend.unlock("528491"));
    shell::lock(); tick();
    shell::key(LV_KEY_ENTER); tick();
    fill("392581"); shell::key(LV_KEY_ENTER); tick();
    CHECK(!findType(lv_scr_act(),&lv_textarea_class));
    // A user preference of lights off must not be overwritten when waking.
    shell::model().settings.frontlight=0;
    shell::model().settings.kbd_backlight=false;
    singleSide(); tick();
    CHECK(!backend.lightingAwake());
    singleSide(); tick();
    CHECK(backend.lightingAwake() && backend.effectiveFrontlight()==0 && !backend.effectiveKeyboardLight());
    fill("392581"); shell::key(LV_KEY_ENTER); tick();
    CHECK(!findType(lv_scr_act(),&lv_textarea_class));
    CHECK(shell::model().settings.frontlight==0 && !shell::model().settings.kbd_backlight);
    // Deliberate five-press gesture from unlocked state. Four presses must
    // never expose emergency controls; no call until full continuous drag.
    shell::userInput();
    for(int i=0;i<4;++i){shell::sideButton();tick();CHECK(!findLabel(lv_scr_act(),"Call 112"));}
    shell::sideButton();tick();CHECK(findLabel(lv_scr_act(),"Call 112"));
    CHECK(backend.lightingAwake());CHECK(!findType(lv_scr_act(),&lv_textarea_class));
    snap("43-emergency-sliders");
    auto trackArea=[](const char* title){auto* l=findLabel(lv_scr_act(),title);CHECK(l);lv_area_t a{};lv_obj_get_coords(lv_obj_get_parent(l),&a);CHECK(a.x1>=0&&a.x2<240&&a.y1>=0&&a.y2<320);return a;};
    auto slide=[&](const char* title,bool full){
        const auto a=trackArea(title);int y=(a.y1+a.y2)/2;
        touchPt={lv_coord_t(a.x1+25),lv_coord_t(y)};touchDown=true;tick();
        touchPt={lv_coord_t((a.x1+a.x2)/2),lv_coord_t(y)};tick();
        if(full){touchPt={lv_coord_t(a.x2-10),lv_coord_t(y)};tick();}
        touchDown=false;tick();
    };
    const auto a=trackArea("Call 112");
    tapPoint(a.x2-10,(a.y1+a.y2)/2);CHECK(shell::model().call.state==model::CallState::Idle);
    slide("Call 112",false);CHECK(shell::model().call.state==model::CallState::Idle);
    slide("Call emergency contact",true);CHECK(shell::model().call.number=="+390000000001");
    backend.hangUp();tick();CHECK(findLabel(lv_scr_act(),"Unlock"));
    for(int i=0;i<5;++i){shell::sideButton();tick();}
    CHECK(findLabel(lv_scr_act(),"Power off"));
    slide("Call 112",true);CHECK(shell::model().call.number=="112");
    backend.hangUp();tick();CHECK(findLabel(lv_scr_act(),"Unlock"));
    for(int i=0;i<5;++i){shell::sideButton();tick();}
    CHECK(findLabel(lv_scr_act(),"Power off"));click("Cancel");
    CHECK(findLabel(lv_scr_act(),"Unlock"));CHECK(!backend.lightingAwake());
    // Sleep keeps selected art and remains locked; touch/motion wakes only the face.
    CHECK(findLabel(lv_scr_act(),"Sleep"));snap("45-lock-sleep");
    click("Sleep");CHECK(!findLabel(lv_scr_act(),"Unlock"));CHECK(!backend.lightingAwake());CHECK(findType(lv_scr_act(),&lv_img_class));CHECK(findLabel(lv_scr_act(),std::string("Bothy")+TR(" is asleep")));snap("46-sleep");
    {bothy::alarm::Entry alarm;alarm.used=alarm.enabled=1;alarm.hour=7;CHECK(backend.saveAlarm(0,alarm));backend.alarmBook.entries[0].next=backend.now()-1;tick();CHECK(findLabel(lv_scr_act(),"Stop"));CHECK(backend.lightingAwake());shell::key('x');tick();CHECK(backend.alarmBook.ring());click("Stop");CHECK(findLabel(lv_scr_act(),"Unlock"));CHECK(!backend.lightingAwake());CHECK(backend.eraseAlarm(0));click("Sleep");}
    for(int i=0;i<10;++i)tick();
    backend.mockMotion(false);tick();CHECK(findLabel(lv_scr_act(),"Unlock"));
    click("Sleep");tapPoint(220,180);CHECK(findLabel(lv_scr_act(),"Unlock"));
    // Motion alert, deliberate slider cancel and no accidental transmission.
    shell::model().settings.fall_detection=true;
    backend.mockMotion(true);tick();CHECK(findLabel(lv_scr_act(),"Cancel SOS"));snap("47-fall-sos");
    slide("Cancel SOS",false);CHECK(findLabel(lv_scr_act(),"Cancel SOS"));
    slide("Cancel SOS",true);CHECK(backend.fallAlerts()==0);CHECK(findLabel(lv_scr_act(),"Unlock"));
    click("Sleep");backend.mockMotion(true);tick();CHECK(findLabel(lv_scr_act(),"Cancel SOS"));
    for(int i=0;i<51;++i)tick();CHECK(backend.fallAlerts()==1);CHECK(findLabel(lv_scr_act(),"Unlock"));
    for(int i=0;i<30;++i)tick();CHECK(backend.fallAlerts()==1);
    // Sleep -> incoming call -> mute with first physical key -> reject, still locked.
    shell::model().status.modem=model::ModemState::Idle;
    click("Sleep");CHECK(backend.inject("call",""));tick();
    CHECK(shell::model().call.state==model::CallState::Incoming);
    CHECK(backend.alertActive());CHECK(backend.lightingAwake());
    CHECK(findLabel(lv_scr_act(),"Incoming call"));CHECK(findLabel(lv_scr_act(),"Voicemail"));
    CHECK(findLabel(lv_scr_act(),"+39 000 000 0001"));
    snap("66-incoming-locked");
    shell::key(LV_KEY_ENTER);tick();
    CHECK(!backend.alertActive());CHECK(shell::model().call.state==model::CallState::Incoming);
    click("Voicemail");CHECK(findLabel(lv_layer_top(),"Continue"));click("Continue");tick();
    CHECK(shell::model().call.state==model::CallState::Idle);CHECK(findLabel(lv_scr_act(),"Unlock"));
        // Games and step UI reachable through full eight-tile launcher.
    singleSide();tick();fill("392581");shell::key(LV_KEY_ENTER);tick();
    CHECK(findLabel(lv_scr_act(),"Games"));CHECK(findLabel(lv_scr_act(),"Tools"));snap("48-eight-apps");
    click("Games");CHECK(findLabel(lv_scr_act(),"Trail"));snap("49-games");
    {bothy::games::HighScores scores;for(unsigned i=1;i<=10;i++)CHECK(scores.insert(i*100,"XYZ"));CHECK(backend.saveHighScores(0,scores));}
    click("Trail");tick();CHECK(findLabel(lv_scr_act(),"High scores"));CHECK(findLabel(lv_scr_act(),"10"));CHECK(findLabel(lv_scr_act(),"1000"));snap("62-high-scores");click("New");tick();snap("50-trail");shell::key('w');for(int i=0;i<6;++i)tick();
    shell::touchKey(shell::TouchKey::Left);tick();CHECK(findLabel(lv_scr_act(),"Exit game?"));snap("64-game-confirm");
    shell::key(LV_KEY_ENTER);tick();CHECK(!findLabel(lv_scr_act(),"Exit game?"));
    shell::touchKey(shell::TouchKey::Left);tick();CHECK(findLabel(lv_scr_act(),"Exit game?"));shell::touchKey(shell::TouchKey::Left);tick();CHECK(!findLabel(lv_scr_act(),"Exit game?"));
    shell::back();tick();click("Yes");
    click("Rebound");tick();CHECK(findLabel(lv_scr_act(),"High scores"));click("New");tick();shell::key('w');shell::key('a');tick();snap("51-rebound");shell::back();tick();click("Yes");
    click("Stack");tick();CHECK(findLabel(lv_scr_act(),"High scores"));click("New");tick();shell::key('p');shell::key('w');tick();snap("52-stack");shell::back();tick();click("Yes");
    {auto scores=backend.highScores(2);CHECK(scores.insert(5000,"---"));CHECK(backend.saveHighScores(2,scores));}
    click("Stack");CHECK(findLabel(lv_scr_act(),"5000"));click("New");CHECK(findLabel(lv_scr_act(),"New high score"));fill("ABC");click("Save");CHECK(findLabel(lv_scr_act(),"ABC"));CHECK(backend.highScores(2).pending()<0);snap("63-high-score-saved");
    shell::back();tick();shell::back();tick();click("Tools");click("Steps");snap("53-steps");CHECK(findLabel(lv_scr_act(),"1243"));
    singleSide();tick();CHECK(findLabel(lv_scr_act(),"Unlock"));
    for(int i=0;i<5;++i){shell::sideButton();tick();}
    slide("Power off",false);CHECK(findLabel(lv_scr_act(),"Power off"));
    {auto a=trackArea("Power off");int y=(a.y1+a.y2)/2;
      shell::pointerSample(a.x2-10,y,true);shell::pointerSample(a.x2-10,y,false);tick();CHECK(!backend.mockPowerOff());
      shell::pointerSample(a.x1+25,y,true);shell::pointerSample(a.x2-10,y,true);shell::pointerSample(0,0,false);tick();}CHECK(backend.mockPowerOff());CHECK(findLabel(lv_scr_act(),std::string("Bothy")+TR(" is off")));snap("56-power-off");
    // Pure calendar edge cases in Central Europe.
    setenv("TZ", clock::zones[0].posix, 1); tzset();
    int64_t epoch=0;
    CHECK(clock::parseLocal("2028-02-29 12:00",epoch));
    CHECK(!clock::parseLocal("2027-02-29 12:00",epoch));
    CHECK(!clock::parseLocal("2026-03-29 02:30",epoch));
    CHECK(!clock::parseLocal("2026-10-25 02:30",epoch));
    CHECK(!clock::parseLocal("2026-12-16 24:00",epoch));
    CHECK(!clock::parseLocal("2026-12-16 12:60",epoch));
    shell::stop();
    shell::start(backend,nullptr,{},options);tick();
    CHECK(i18n::current()==config.language);
    CHECK(shell::model().settings.language==config.language);
    shell::stop();
    FakeBackend::Config slowConfig; slowConfig.pin="392581"; slowConfig.auth_delay_ms=120000;
    FakeBackend slow(slowConfig,{});
    options.auto_lock=true;
    shell::start(slow,nullptr,{},options); tick();
    shell::model().settings.auto_lock_s=30;
    singleSide(); tick(); CHECK(slow.lightingAwake());
    fill("392581"); shell::key(LV_KEY_ENTER); tick();
    CHECK(findLabel(lv_scr_act(),"Checking code… The first unlock after restart may take a few seconds."));
    snap("12-checking");
    for(int i=0;i<590;++i) tick();
    CHECK(findLabel(lv_scr_act(),"Checking code… The first unlock after restart may take a few seconds."));
    for(int i=0;i<20;++i) tick();
    CHECK(findLabel(lv_scr_act(),"Settings"));
    for(int i=0;i<100;++i) tick();
    CHECK(findLabel(lv_scr_act(),"Settings"));
    for(int i=0;i<70;++i) tick();
    CHECK(!findLabel(lv_scr_act(),"Settings"));
    CHECK(!slow.lightingAwake());
    singleSide(); tick(); CHECK(slow.lightingAwake());
    fill("392581"); shell::key(LV_KEY_ENTER); tick();
    CHECK(findLabel(lv_scr_act(),"Checking code… The first unlock after restart may take a few seconds."));
    singleSide(); tick();
    CHECK(!slow.lightingAwake());CHECK(!findLabel(lv_scr_act(),"Checking code..."));
    for(int i=0;i<610;++i) tick();
    CHECK(!findLabel(lv_scr_act(),"Settings")); // cancelled auth must not unlock
    CHECK(!slow.lightingAwake());
    std::puts("UI flow, keyboard touch pages, lighting, calendar and delayed-auth regression checks passed");
    return 0;
}
