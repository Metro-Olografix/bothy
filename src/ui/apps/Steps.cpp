#include "../I18n.h"
#include <cstdlib>
#include <algorithm>
#include "Apps.h"
#include "../Shell.h"
#include "../Theme.h"
#include "../Widgets.h"
namespace bothy::ui::apps {namespace {
class Steps final:public PagedApp {
 unsigned goal=6000;
public:
 void onStart(lv_obj_t* root)override{auto v=shell::backend().utilityLoad("stepgoal");if(!v.empty()){auto g=std::strtoul(v.c_str(),nullptr,10);if(g>=1000&&g<=30000)goal=g;}PagedApp::onStart(root);}
 const char* id() const override{return "steps";} const char* name()const override{return TR("Steps");} const char* icon()const override{return LV_SYMBOL_GPS;} char shortcut()const override{return 'z';}
 void onChange(const Change& c)override{if(c.what==Change::Motion||c.what==Change::Settings)invalidate();}
protected:
 void build(lv_obj_t* root,const Page&)override{
  auto* pg=w::page(root);w::header(pg,TR("Steps"));body_=w::scrollBody(pg);
  auto& m=shell::model();auto* big=w::label(body_,std::to_string(m.motion.steps),theme::kFontHuge,false);lv_obj_set_width(big,220);lv_obj_set_style_text_align(big,LV_TEXT_ALIGN_CENTER,0);
  auto* sub=w::label(body_,TR("Steps since reset"),theme::kFontBody,false);lv_obj_set_width(sub,220);lv_obj_set_style_text_align(sub,LV_TEXT_ALIGN_CENTER,0);
  auto* bar=lv_bar_create(body_);lv_obj_set_size(bar,216,12);lv_bar_set_range(bar,0,100);lv_bar_set_value(bar,int(std::min<uint64_t>(100,uint64_t(m.motion.steps)*100/goal)),LV_ANIM_OFF);lv_obj_set_style_bg_color(bar,theme::paper(),LV_PART_MAIN);lv_obj_set_style_border_width(bar,1,LV_PART_MAIN);lv_obj_set_style_border_color(bar,theme::ink(),LV_PART_MAIN);lv_obj_set_style_bg_color(bar,theme::ink(),LV_PART_INDICATOR);
  w::valueRow(body_,TR("Step goal"),std::to_string(goal),[this]{std::vector<std::pair<std::string,w::Fn>> opts;for(unsigned n:{1000u,3000u,6000u,10000u,15000u,20000u})opts.push_back({std::to_string(n),[this,n]{if(shell::backend().utilitySave("stepgoal",std::to_string(n))){goal=n;invalidate();}}});w::choose(TR("Step goal"),opts);});
  w::valueRow(body_,TR("Steps"),m.settings.step_counter?TR("On"):TR("Off"),[]{auto& s=shell::model().settings;s.step_counter=!s.step_counter;shell::settingsChanged();});
  w::label(body_,!m.motion.available?TR("Sensor unavailable"):m.motion.counting?(m.motion.stationary?TR("Stationary"):TR("Listening")):TR("Counting disabled"),theme::kFontSmall);
  w::button(w::buttonRow(body_),TR("Reset"),[]{w::confirm(TR("Reset step counter"),TR("The count starts again at zero."),TR("Reset"),[]{shell::backend().resetSteps();});});
  w::valueRow(body_,TR("Motion wake"),m.settings.motion_wake?TR("On"):TR("Off"),[]{auto& s=shell::model().settings;s.motion_wake=!s.motion_wake;shell::settingsChanged();});
  w::valueRow(body_,TR("Detect falls"),m.settings.fall_detection?(m.motion.fall_ready?TR("On"):TR("Not ready")):TR("Off"),[]{shell::openApp("settings");});
  if(!m.motion.result.empty())w::label(body_,TR(m.motion.result.c_str()),theme::kFontSmall);
  w::label(body_,TR("Configure SOS in Settings > Emergency. The sensor estimates steps; it is not a medical device."),theme::kFontSmall);
 }
};}
App* makeSteps(){return new Steps;}
}
