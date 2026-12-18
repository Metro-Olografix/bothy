#include "../I18n.h"
#include "Apps.h"
#include "../Shell.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "../../games/Arcade.h"
#include <cctype>
#include <cstring>
#include <cstdio>
namespace bothy::ui::apps { namespace {
class Games final:public App {
 enum Mode{Menu,Trail,Rebound,Stack}; Mode mode=Menu;
 games::Trail trail;games::Rebound rebound;games::Stack stack;
 lv_obj_t* root=nullptr,*canvas=nullptr,*stats=nullptr,*foot=nullptr;
 static constexpr int cw=240,ch=218,pitch=30;
 std::array<uint8_t,8+pitch*ch> bitmap{};lv_img_dsc_t desc{};
 bool exitConfirm=false,paused=false,dirty=false,sound=true,music=true,running=false,entry=false;
 games::HighScores records;uint32_t earned=0;int pendingRank=-1;std::string initials;
 lv_obj_t* initialsField=nullptr;
 int hygieneScore=0,hygieneLines=0,hygieneLives=3;uint32_t last=0;
 uint32_t lastDown=0,lastSide=0;char sideHeld=0;
 void beep(uint8_t e){if(sound)shell::backend().gameSound(e);}
 void pixel(int x,int y,bool black=true){if(x<0||x>=cw||y<0||y>=ch)return;auto& b=bitmap[8+y*pitch+x/8];auto mask=uint8_t(0x80>>(x%8));if(black)b|=mask;else b&=~mask;}
 void rect(int x,int y,int w,int h,bool fill=true){for(int j=0;j<h;j++)for(int i=0;i<w;i++)if(fill||j==0||j==h-1||i==0||i==w-1)pixel(x+i,y+j);}
 void block(int x,int y,int side,int type){rect(x,y,side,side,false);if(type%2==0)rect(x+2,y+2,side-4,side-4);else for(int j=2;j<side-2;j++)for(int i=2;i<side-2;i++)if((i+j+type)%4==0)pixel(x+i,y+j);}
 void finish(){
  if(!running)return;
  auto score=mode==Trail?trail.score:mode==Rebound?rebound.score:stack.score;
  running=false;shell::backend().gameMusic(0);shell::arcadeMode(false);shell::requestFullRefresh();
  earned=uint32_t(std::max(0,score));entry=records.qualifies(earned);initials="";pendingRank=-1;
  if(entry){auto next=records;if(next.insert(earned,"---")&&shell::backend().saveHighScores(unsigned(mode)-1,next)){records=next;pendingRank=records.pending();}}
  dirty=true;
 }
 void submit(){
  if(!entry)return;
  auto text=initials;
  for(char& c:text)c=char(std::toupper(static_cast<unsigned char>(c)));
  if(!games::HighScores::validInitials(text.c_str())){shell::toast(TR("Enter three initials"),TR("Use A–Z or 0–9."));return;}
  auto next=records;bool inserted=pendingRank>=0?next.complete(unsigned(pendingRank),text.c_str()):next.insert(earned,text.c_str());if(!inserted||!shell::backend().saveHighScores(unsigned(mode)-1,next)){shell::toast(TR("Cannot save score"),TR("Try again"));return;}
  records=next;entry=false;pendingRank=-1;initialsField=nullptr;dirty=true;
 }
 void checkEvents(){
  if(mode==Trail&&trail.score!=hygieneScore){hygieneScore=trail.score;shell::requestFullRefresh();}
  if(mode==Rebound&&rebound.lives!=hygieneLives){hygieneLives=rebound.lives;shell::requestFullRefresh();}
  if(mode==Stack&&stack.lines!=hygieneLines){hygieneLines=stack.lines;shell::requestFullRefresh();}
  if((mode==Trail&&trail.over)||(mode==Rebound&&rebound.over)||(mode==Stack&&stack.over))finish();
 }
 void draw(){
  if(!canvas)return;
  std::fill(bitmap.begin()+8,bitmap.end(),0);
  std::string info,help;
  if(mode==Trail){rect(22,5,196,206,false);rect(21,4,198,208,false);
   for(int i=0;i<trail.length;i++){auto p=trail.body[i];int x=25+p.x*10,y=9+p.y*10;
    rect(x+1,y+1,8,8);pixel(x+1,y+1,false);pixel(x+8,y+8,false);
    if(i>0){auto q=trail.body[i-1];rect(x+4+(q.x-p.x)*4,y+4+(q.y-p.y)*4,3,3);}
    if(i==0){int ex=x+4+trail.dx*2,ey=y+4+trail.dy*2;pixel(ex-trail.dy*2,ey+trail.dx*2,false);pixel(ex+trail.dy*2,ey-trail.dx*2,false);}
    else if(i!=trail.length-1)rect(x+3,y+3,4,4,false),pixel(x+4,y+4,false);
   }
   auto f=trail.food;int fx=25+f.x*10,fy=9+f.y*10;rect(fx+2,fy+3,6,5);rect(fx+3,fy+2,4,7);pixel(fx+4,fy+1);pixel(fx+5,fy);pixel(fx+3,fy+4,false);info=TR("Score ")+std::to_string(trail.score);help=trail.over?(trail.won?TR("Field complete"):TR("Trail ended")):TR("WASD | B music | M FX");}
  else if(mode==Rebound){rect(21,5,198,206,false);for(int r=0;r<games::Rebound::rows;r++)for(int c=0;c<games::Rebound::cols;c++)if(rebound.bricks[r*8+c]){rect(24+c*24,17+r*12,22,10,false);if((r+c)%2)rect(26+c*24,19+r*12,18,6);}
   rect(22+rebound.px-21,197,42,4);rect(22+rebound.bx-2,5+rebound.by-2,5,5);info="L"+std::to_string(rebound.level)+TR("  Score ")+std::to_string(rebound.score)+TR("  Lives ")+std::to_string(rebound.lives);help=rebound.over?TR("Run ended"):rebound.launched?TR("A D | B music | M FX"):TR("W or Enter to launch");}
  else if(mode==Stack){rect(10,4,108,208,false);for(int y=2;y<22;y++)for(int x=0;x<10;x++)if(auto k=stack.field[y*10+x])block(14+x*10,8+(y-2)*10,10,k);
   if(!stack.over){int ghost=stack.y;while(stack.fits(stack.x,ghost+1,stack.rot))++ghost;for(auto p:games::Stack::cells(stack.kind,stack.rot)){int y=ghost+p.y-2;if(y>=0&&y<20)rect(14+(stack.x+p.x)*10+3,8+y*10+3,4,4,false);}for(auto p:games::Stack::cells(stack.kind,stack.rot)){int y=stack.y+p.y-2;if(y>=0&&y<20)block(14+(stack.x+p.x)*10,8+y*10,10,stack.kind+1);}}
   rect(146,16,76,54,false);for(auto p:games::Stack::cells(stack.next,0))block(159+p.x*13,23+p.y*13,13,stack.next+1);
   rect(146,92,76,54,false);if(stack.held>=0)for(auto p:games::Stack::cells(stack.held,0))block(159+p.x*13,99+p.y*13,13,stack.held+1);
   // Labels beside the field are actual font objects, not a second raster font.
   info=TR("Lv ")+std::to_string(stack.level)+TR("  Lines ")+std::to_string(stack.lines)+"  "+std::to_string(stack.score);help=stack.over?TR("Stack ended"):stack.spin?TR("Corner spin!"):TR("Space | B music | M FX");}
  lv_label_set_text(stats,info.c_str());lv_label_set_text(foot,(paused?TR("Paused | Space resume"):help).c_str());lv_img_cache_invalidate_src(&desc);lv_obj_invalidate(canvas);
 }
 void build(){if(!root)return;initialsField=canvas=stats=foot=nullptr;lv_obj_clean(root);w::newPageGroup();auto* page=w::page(root);
  if(mode==Menu){w::header(page,TR("Games"));auto* body=w::scrollBody(page);
   w::iconRow(body,0xE11B,"Trail",TR("Grow a signal trail"),"", [this]{select(Trail);});
   w::iconRow(body,0xE11C,"Rebound",TR("Clear a field of targets"),"", [this]{select(Rebound);});
   w::iconRow(body,0xE11D,"Stack",TR("Falling blocks, levels & spins"),"", [this]{select(Stack);});
   canvas=stats=foot=nullptr;return;}
  auto* font=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0);
  w::header(page,mode==Trail?"Trail":mode==Rebound?"Rebound":"Stack",entry||exitConfirm?nullptr:TR("New"),[this]{if(!entry){if(records.pending()>=0){pendingRank=records.pending();earned=records.entries[pendingRank].points;entry=true;dirty=true;}else start(mode);}});
  if(exitConfirm){
   auto* body=w::scrollBody(page);w::section(body,TR("Exit game?"));
   w::label(body,TR("Progress will be lost. Press any key to resume."));
   auto* actions=w::buttonRow(body);
   w::button(actions,TR("No"),[this]{resumeGame();},true);
   w::button(actions,TR("Yes"),[this]{exitConfirm=false;running=false;paused=false;mode=Menu;dirty=true;shell::requestFullRefresh();});
   return;
  }
  if(!running){
   auto* body=w::scrollBody(page);
   if(entry){w::section(body,TR("New high score"));w::label(body,std::to_string(earned),theme::kFontTitle);initialsField=w::textarea(body,TR("Three initials"),true);lv_textarea_set_max_length(initialsField,3);lv_textarea_set_accepted_chars(initialsField,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");lv_textarea_set_text(initialsField,initials.c_str());w::on(initialsField,LV_EVENT_VALUE_CHANGED,[this]{initials=lv_textarea_get_text(initialsField);});w::button(w::buttonRow(body),TR("Save"),[this]{submit();},true);return;}
   w::section(body,TR("High scores"));
   lv_obj_set_style_pad_row(body,0,0);
   for(unsigned i=0;i<10;++i){const auto& e=records.entries[i];char rank[8];std::snprintf(rank,sizeof rank,"%02u",i+1);auto* line=w::buttonRow(body);lv_obj_set_height(line,21);lv_obj_set_style_pad_all(line,0,0);auto* r=w::label(line,rank,theme::kFontStatus,false);lv_obj_set_width(r,34);auto* n=w::label(line,e.initials,theme::kFontStatus,false);lv_obj_set_width(n,65);auto* points=w::label(line,e.points?std::to_string(e.points):"—",theme::kFontStatus,false);lv_obj_set_flex_grow(points,1);lv_obj_set_style_text_align(points,LV_TEXT_ALIGN_RIGHT,0);}
   return;
  }
  stats=w::label(page,"",font,false);lv_obj_set_width(stats,240);lv_obj_set_style_text_align(stats,LV_TEXT_ALIGN_CENTER,0);
  bitmap.fill(0);bitmap[0]=bitmap[1]=bitmap[2]=bitmap[3]=255;bitmap[7]=255;
  desc={};desc.header.cf=LV_IMG_CF_INDEXED_1BIT;desc.header.w=cw;desc.header.h=ch;desc.data_size=bitmap.size();desc.data=bitmap.data();
  canvas=lv_img_create(page);lv_img_set_src(canvas,&desc);lv_obj_clear_flag(canvas,LV_OBJ_FLAG_CLICKABLE);
  if(mode==Stack){
   auto side=[&](const char* text,int x,int y){auto* l=lv_label_create(canvas);lv_obj_remove_style_all(l);lv_obj_set_style_text_font(l,font,0);lv_label_set_text(l,text);lv_obj_set_pos(l,x,y);};
   side(TR("NEXT"),146,1);side(TR("HOLD  O"),146,77);side(TR("A D Move"),138,154);side(TR("P L Turn"),138,169);side(TR("W Drop"),138,184);side(TR("S Down"),138,199);
  }
  foot=w::label(page,"",font,false);lv_obj_set_width(foot,240);lv_obj_set_style_text_align(foot,LV_TEXT_ALIGN_CENTER,0);
  draw();
 }
 void select(Mode m){mode=m;running=false;entry=false;exitConfirm=false;records=shell::backend().highScores(unsigned(m)-1);pendingRank=records.pending();dirty=true;shell::arcadeMode(false);}
 void start(Mode m){mode=m;running=true;entry=false;exitConfirm=false;paused=false;hygieneScore=hygieneLines=0;hygieneLives=3;shell::arcadeMode(true);shell::requestFullRefresh();auto seed=shell::uptimeMs()+19;trail.reset(seed);rebound.reset();stack.reset(seed);last=shell::uptimeMs();lastDown=lastSide=last;sideHeld=0;shell::backend().gameMusic(music?uint8_t(mode):0);dirty=true;}
 void resumeGame(){exitConfirm=false;paused=false;last=shell::uptimeMs();lastDown=lastSide=last;sideHeld=0;shell::arcadeMode(true);shell::backend().gameMusic(music?uint8_t(mode):0);dirty=true;}
public:
 const char* id()const override{return "games";}const char* name()const override{return TR("Games");}const char* icon()const override{return LV_SYMBOL_PLAY;}char shortcut()const override{return 'g';}
 void onStart(lv_obj_t* r)override{root=r;mode=Menu;build();}
 void onStop()override{shell::arcadeMode(false);shell::backend().gameMusic(0);shell::backend().gameSound(0);lv_img_cache_invalidate_src(&desc);root=canvas=stats=foot=nullptr;mode=Menu;}
 void onPause()override{paused=true;shell::arcadeMode(false);shell::backend().gameMusic(0);shell::backend().gameSound(0);}
 void onResume()override{dirty=true;last=shell::uptimeMs();}
 bool onBack()override{if(mode==Menu)return false;if(exitConfirm){resumeGame();return true;}if(running){exitConfirm=paused=true;shell::arcadeMode(false);shell::backend().gameMusic(0);shell::backend().gameSound(0);dirty=true;return true;}if(entry){submit();return true;}shell::arcadeMode(false);shell::requestFullRefresh();shell::backend().gameMusic(0);shell::backend().gameSound(0);mode=Menu;dirty=true;return true;}
 bool onTouchKey(unsigned k)override{if(exitConfirm){resumeGame();return true;}if(running&&k==0){onBack();return true;}return false;}
 bool onAction()override{if(exitConfirm){resumeGame();return true;}if(mode==Menu)return false;if(entry){submit();return true;}if(!running){if(records.pending()>=0){pendingRank=records.pending();earned=records.entries[pendingRank].points;entry=true;dirty=true;}else start(mode);return true;}paused=!paused;shell::backend().gameMusic(!paused&&music?uint8_t(mode):0);shell::arcadeMode(!paused);last=shell::uptimeMs();draw();return true;}
 bool onKey(uint32_t k)override{if(exitConfirm){resumeGame();return true;}if(mode==Menu)return false;if(entry){if(k==LV_KEY_ENTER){submit();return true;}return false;}if(!running){if(k==LV_KEY_ENTER){onAction();return true;}return false;}auto c=k<128?std::tolower(int(k)):0;auto now=shell::uptimeMs();if(c=='b'){music=!music;shell::backend().gameMusic(music&&!paused?uint8_t(mode):0);shell::toast(TR("Game music"),music?TR("On"):TR("Off"));return true;}if(c=='m'){sound=!sound;shell::toast(TR("Game sound"),sound?TR("On"):TR("Off"));if(sound)beep(1);else shell::backend().gameSound(0);return true;}if(c==' '){onAction();return true;}if(paused)return c=='w'||c=='a'||c=='s'||c=='d'||c=='p'||c=='l';
  if(mode==Trail){int x=0,y=0;if(c=='w')y=-1;else if(c=='a')x=-1;else if(c=='s')y=1;else if(c=='d')x=1;else return false;if(trail.turnNow(x,y))last=now;}
  else if(mode==Rebound){if(c=='a')rebound.move(-14);else if(c=='d')rebound.move(14);else if(c=='w'||k==LV_KEY_ENTER)rebound.launch();else if(c=='s'){onAction();return true;}else return false;}
  else{if(c=='a'){stack.move(-1,0,now);sideHeld=c;lastSide=now;}else if(c=='d'){stack.move(1,0,now);sideHeld=c;lastSide=now;}else if(c=='s'){if(stack.move(0,1,now))++stack.score;lastDown=now;last=now;}else if(c=='w'){stack.drop(now);beep(2);}else if(c=='p')stack.turn(1,now);else if(c=='l')stack.turn(-1,now);else if(c=='o'||c=='h')stack.hold();else return false;}
  if(!(mode==Stack&&c=='w'))beep(1);checkEvents();if(running)draw();return true;
 }
 void tick(uint32_t now)override{
  if(dirty){dirty=false;build();}if(mode==Menu||paused||!running)return;
  bool changed=false;auto& be=shell::backend();
  if(mode==Stack&&!stack.over){
   // Each physical key has independent state. S tap is one cell; held S repeats
   // gradually without hard-dropping, while A/D and P/L remain independent.
   if(be.heldKey('s')&&now-lastDown>=240){lastDown=now;last=now;if(stack.move(0,1,now)){++stack.score;changed=true;}else{stack.tick(now);changed=true;}}
   char side=be.heldKey('a')&&!be.heldKey('d')?'a':be.heldKey('d')&&!be.heldKey('a')?'d':0;
   if(side&&side==sideHeld&&now-lastSide>=280){lastSide=now;changed|=stack.move(side=='a'?-1:1,0,now);}
   if(!side)sideHeld=0;
  }
  auto interval=mode==Trail?trail.interval():mode==Stack?stack.interval():700u;
  if(now-last>=interval){
   last=now;
   if(mode==Trail&&!trail.over){int old=trail.score;trail.tick();if(trail.over)beep(3);else if(trail.score!=old)beep(2);changed=true;}
   else if(mode==Rebound&&!rebound.over){auto old=rebound.score;auto lives=rebound.lives;rebound.tick();if(lives!=rebound.lives)beep(3);else if(old!=rebound.score)beep(2);changed=true;}
   else if(mode==Stack&&!stack.over){auto old=stack.lines;stack.tick(now);if(stack.over)beep(3);else if(old!=stack.lines)beep(2);changed=true;}
  }
  if(changed){checkEvents();if(running)draw();}
 }

}; }
App* makeGames(){return new Games;}
}
