#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <initializer_list>
namespace bothy::games {
struct Rng { uint32_t v=1; unsigned next(unsigned n){v^=v<<13;v^=v>>17;v^=v<<5;return n?v%n:0;} };
struct Point { int x,y; bool operator==(Point a)const{return x==a.x&&y==a.y;} };
struct Trail {
 static constexpr int W=19,H=20;
 std::array<Point,W*H> body{}; int length=3,dx=1,dy=0,nx=1,ny=0,score=0; Point food{}; bool over=false,won=false; Rng rng;
 void reset(uint32_t seed){*this=Trail{};rng.v=seed?seed:1;body[0]={8,10};body[1]={7,10};body[2]={6,10};spawn();}
 void spawn(){if(length==W*H){over=won=true;return;}int skip=rng.next(W*H-length);for(int y=0;y<H;y++)for(int x=0;x<W;x++){Point p{x,y};if(std::find(body.begin(),body.begin()+length,p)==body.begin()+length){if(!skip--){food=p;return;}}}}
 void steer(int x,int y){if(x*dx+y*dy!=-1){nx=x;ny=y;}}
 bool turnNow(int x,int y){if(over||x*dx+y*dy!=0||std::abs(x)+std::abs(y)!=1)return false;steer(x,y);tick();return true;}
 void tick(){if(over)return;dx=nx;dy=ny;Point p{body[0].x+dx,body[0].y+dy};bool grow=p==food;
 if(p.x<0||p.y<0||p.x>=W||p.y>=H||std::find(body.begin(),body.begin()+length-(grow?0:1),p)!=body.begin()+length-(grow?0:1)){over=true;return;}
 if(grow)++length;
 for(int i=length-1;i>0;i--)body[i]=body[i-1];
 body[0]=p;if(grow){score+=10;spawn();}}
 unsigned interval()const{return std::max(320,800-score*5);}
};
struct Rebound {
 static constexpr int W=196,H=204, rows=5,cols=8;
 std::array<bool,rows*cols> bricks{}; int px=98,bx=98,by=180,vx=3,vy=-4,score=0,lives=3,level=1;bool launched=false,over=false;
 void field(){for(int r=0;r<rows;r++)for(int c=0;c<cols;c++)bricks[r*cols+c]=((r+c+level)%7!=0);bx=px;by=180;launched=false;}
 void reset(){*this=Rebound{};field();}
 void move(int d){px=std::clamp(px+d,21,W-21);if(!launched)bx=px;}
 void launch(){if(!over&&!launched){launched=true;vx=3;vy=-4;}}
 void tick(){if(over||!launched)return;
 // Substeps prevent crossing thin bricks or paddle undetected.
 for(int k=0;k<4;k++){int ox=bx,oy=by;bx+=vx;by+=vy;if(bx<=3||bx>=W-3){bx=std::clamp(bx,3,W-3);vx=-vx;}if(by<=3){by=3;vy=std::abs(vy);}
 if(vy>0&&oy<189&&by>=189&&std::abs(bx-px)<=24){by=188;vy=-std::abs(vy);vx=std::clamp((bx-px)/5,-5,5);if(!vx)vx=2;}
 if(by>H){if(--lives==0)over=true;else{launched=false;bx=px;by=180;}return;}
 int row=(by-12)/12,col=(bx-2)/24;
 if(by>=12&&by<12+rows*12&&bx>=2&&col>=0&&col<cols&&bricks[row*cols+col]){bricks[row*cols+col]=false;score+=10*level;if(oy<12+row*12||oy>=24+row*12)vy=-vy;else vx=-vx;bx=ox;by=oy;}
 if(std::none_of(bricks.begin(),bricks.end(),[](bool x){return x;})){++level;field();return;}
 }}
};
// Original falling-block rules: 10x20 play field, shuffled seven shapes, preview,
// rotations with bounded wall/floor offsets, spin corner bonus, levels and lock delay.
// Independent scoring and kick order; not a licensed or guideline-certified game.
struct Stack {
 static constexpr int W=10,H=20,hidden=2;
 using Cells=std::array<Point,4>;
 static constexpr Cells shapes[7]={
  {{{0,1},{1,1},{2,1},{3,1}}}, {{{1,0},{2,0},{1,1},{2,1}}},
  {{{1,0},{0,1},{1,1},{2,1}}}, {{{1,0},{2,0},{0,1},{1,1}}},
  {{{0,0},{1,0},{1,1},{2,1}}}, {{{0,0},{0,1},{1,1},{2,1}}}, {{{2,0},{0,1},{1,1},{2,1}}}};
 std::array<uint8_t,W*(H+hidden)> field{};std::array<int,7> bag{};Rng rng;int bagAt=7,kind=0,next=0,held=-1,rot=0,x=3,y=0,score=0,lines=0,level=1,combo=0;bool over=false,lastRotation=false;uint32_t groundedAt=0;bool grounded=false;unsigned resets=0;bool spin=false,canHold=true;
 int draw(){if(bagAt==7){for(int i=0;i<7;i++)bag[i]=i;for(int i=6;i>0;i--)std::swap(bag[i],bag[rng.next(i+1)]);bagAt=0;}return bag[bagAt++];}
 static Cells cells(int k,int r){auto a=shapes[k];if(k==1)return a;for(auto& p:a)for(int i=0;i<r;i++){int ox=p.x;p.x=(k==0?3:2)-p.y;p.y=ox;}return a;}
 bool occupied(int xx,int yy)const{return xx<0||xx>=W||yy<0||yy>=H+hidden||field[yy*W+xx]!=0;}
 bool fits(int xx,int yy,int rr)const{for(auto p:cells(kind,rr))if(occupied(xx+p.x,yy+p.y))return false;return true;}
 void spawn(){kind=next;next=draw();x=3;y=0;rot=0;grounded=false;resets=0;lastRotation=false;canHold=true;over=!fits(x,y,rot);}
 void hold(){if(over||!canHold)return;int prev=kind;if(held<0)spawn();else{kind=held;x=3;y=0;rot=0;grounded=false;resets=0;lastRotation=false;over=!fits(x,y,rot);}held=prev;canHold=false;}
 void reset(uint32_t seed){*this=Stack{};rng.v=seed?seed:1;next=draw();spawn();}
 void moved(uint32_t now){if(grounded&&resets<8){groundedAt=now;++resets;}if(fits(x,y+1,rot))grounded=false;}
 bool move(int dx,int dy,uint32_t now){if(over||!fits(x+dx,y+dy,rot))return false;x+=dx;y+=dy;lastRotation=false;moved(now);return true;}
 bool turn(int dir,uint32_t now){if(over||kind==1)return false;int r=(rot+dir+4)%4;constexpr Point kicks[]={{0,0},{-1,0},{1,0},{0,-1},{-2,0},{2,0},{-1,-1},{1,-1},{0,-2}};for(auto k:kicks)if(fits(x+k.x,y+k.y,r)){x+=k.x;y+=k.y;rot=r;lastRotation=true;moved(now);return true;}return false;}
 void settle(){if(over)return;spin=false;if(kind==2&&lastRotation){int corners=0;for(int dx:{0,2})for(int dy:{0,2})corners+=occupied(x+dx,y+dy);spin=corners>=3;}for(auto p:cells(kind,rot)){if(y+p.y<hidden){over=true;return;}field[(y+p.y)*W+x+p.x]=uint8_t(kind+1);}
 int n=0;for(int j=H+hidden-1;j>=0;){bool full=true;for(int i=0;i<W;i++)full&=field[j*W+i]!=0;if(full){++n;for(int k=j;k>0;k--)for(int i=0;i<W;i++)field[k*W+i]=field[(k-1)*W+i];for(int i=0;i<W;i++)field[i]=0;}else --j;}
 if(n){++combo;score+=(n*n*100+combo*25+(spin?300:0))*level;}else{combo=0;if(spin)score+=150*level;}lines+=n;level=1+lines/10;spawn();}
 void drop(uint32_t now){if(over)return;while(fits(x,y+1,rot)){++y;score+=2;}settle();(void)now;}
 void tick(uint32_t now){if(over)return;if(fits(x,y+1,rot)){++y;grounded=false;}else if(!grounded){grounded=true;groundedAt=now;}else if(now-groundedAt>=650)settle();}
 unsigned interval()const{return std::max(600,1500-(level-1)*100);}
};
}
