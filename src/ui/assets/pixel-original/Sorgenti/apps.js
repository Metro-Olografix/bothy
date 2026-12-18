'use strict';
// Bothy. Source artwork for the 48px bitmap font. Each design unit is
// two panel dots. Values 0..8 indicate area of ink in eighths.
const slugs='sms btchat phone contacts lora settings messaging office media tools library calc calendar tasks games steps player stream notes files navigation ssh rss espnow lxmf rrc mesh trail rebound stack'.split(' ');
const names=['SMS','Chat BT','Telefono','Contatti','LoRa','Impostazioni','Messaggi','Ufficio','Media','Strumenti','Biblioteca','Calcolatrice','Calendario','Attività','Giochi','Contapassi','Lettore','Radio web','Note','File','Navigazione','SSH','RSS','ESP-NOW','LXMF diretto','Chat RRC','Nodo LXMF','Trail','Rebound','Stack'];
const display=[2,3,6,7,8,14,9,5,0,4,1,23,10,11,12,13,16,17,18,19,15,20,21,22,24,25,26,27,28,29];
const icons={};
const pattern=[[0,8,2,10],[12,4,14,6],[3,11,1,9],[15,7,13,5]];
const K=8, abs=Math.abs, min=Math.min,max=Math.max;
let a;
const get=(f,x,y)=>typeof f==='function'?f(x,y):f;
function pix(x,y,t){if(x<0||y<0||x>=48||y>=48)throw Error('overflow '+x+','+y);
  a[y][x]=Number(pattern[y%4][x%4] < 2*get(t,x/2,y/2));}
function r(x,y,w=1,h=1,t=K){for(let j=y*2;j<(y+h)*2;j++)for(let i=x*2;i<(x+w)*2;i++)pix(i,j,t)}
function h(x,y,x2,t=K,w=1){r(x,y,x2-x+1,w,t)}
function v(x,y,y2,t=K,w=1){r(x,y,w,y2-y+1,t)}
function L(points,w=1,t=K,step=1){
 for(let k=0;k<points.length-2;k+=2){
 let [x,y,b,d]=points.slice(k,k+4),n=max(abs(b-x),abs(d-y))/step;
 for(let q=0;q<=n;q++){let p=q/(n||1);r(x+Math.round((b-x)*p/step)*step,y+Math.round((d-y)*p/step)*step,w,w,t)}
 }}
function paint(fn,t=K){for(let y=0;y<24;y++)for(let x=0;x<24;x++)if(fn(x,y))r(x,y,1,1,get(t,x,y))}
function box(x,y,w,h,c=0){
 return (i,j)=>{const l=min(i-x,x+w-i-1),m=min(j-y,y+h-j-1);return l>=0&&m>=0&&l+m>=c}
}
const disk=(x,y,r)=>((i,j)=>(x-i)**2+(y-j)**2<=r*r);
const union=(...f)=>(x,y)=>f.some(g=>g(x,y));
const path=(...p)=>(x,y)=>{
 let inside=false;
 for(let i=0,j=p.length-2;i<p.length;j=i,i+=2){
  let x0=p[i],y0=p[i+1],x1=p[j],y1=p[j+1];
  if((y0>y+.5)!=(y1>y+.5) && x+.5<(x1-x0)*(y+.5-y0)/(y1-y0)+x0)inside=!inside;
 }return inside
};
function skin(m,f=0,weight=1){
 paint(m,(x,y)=>{const u=(dx,dy)=>m(x+dx,y+dy);
 if(!u(-1,0)||!u(1,0)||!u(0,1)||!u(0,-1))return K;
 if(weight==2&&!u(0,2))return K;
 return getDetail(f,x,y,u);
 });
 // Join interior corners on long diagonal edges.
 for(let y=1;y<23;y++) for(let x=1;x<23;x++) if(m(x,y)&&m(x-1,y)&&m(x+1,y)&&m(x,y-1)&&m(x,y+1)){
   for(let i of [-1,1]) for(let j of [-1,1]) if(!m(x+i,y+j)){
      if(!m(x+i+i,y)||!m(x,y+j+j))r(x+(i>0?.5:0),y+(j>0?.5:0),.5,.5);
   }
 }
}
function getDetail(f,x,y,u){return typeof f==='function'?f(x,y,u):f}
function metal(x,y,u){return (!u(0,2)||!u(2,0))?5:!u(0,-2)||!u(-2,0)?0:(!u(0,3)||!u(3,0))?3:(!u(0,4)||!u(4,0))?2:0}
function paper(x,y,u){return !u(0,2)||!u(2,0)?3:!u(0,3)||!u(3,0)?1:0}
const frame=(x,y,w,h,c=1,t=metal,b=1)=>skin(box(x,y,w,h,c),t,b);
function stamp(x,y,rows,p=1,t=8){rows.forEach((s,j)=>[...s].forEach((ch,i)=>{if(ch==='X')r(x+i*p,y+j*p,p,p,t);else if(ch>='0'&&ch<='8') r(x+i*p,y+j*p,p,p,Number(ch))}))}
function make(id,fn){a=Array.from({length:48},()=>Array(48).fill(0));fn();icons[id]=a}

// Telephone. Separate stepped tracking on the two caps.
make('phone',()=>{
 const rows=[[5,8],[3,9],[2,9],[2,10],[1,10],[1,10],[1,9],[1,8],[2,7],[2,7],[3,8],[3,9],[4,10],[5,11],[6,12],[7,13],[8,14],[9,16],[11,19],[12,20],[14,20],[16,19]];
 const shape=(x,y)=>y>=1&&y<=22&&x>=rows[y-1][0]&&x<=rows[y-1][1];
 const end=box(14,13,9,9,3);
 skin(union(shape,end,box(12,15,8,6,2)),(x,y,u)=>!u(0,2)||!u(-2,0)?6:!u(0,3)||!u(-3,0)?4:!u(0,4)||!u(-4,0)?2:0);
 L([5,2,6,2,9,7],1.5);L([15,14,16,15,19,17,21,18],1.5);
 L([6,2,7,2,9,5],1,2);
 r(16,14,4,1,1);r(18,15,3,1,3);
 L([4,6,4,8,6,11,11,16,14,17],1,0);
 L([8,10,9,11,14,16],1,8);
 L([14,1,16,1,19,2,21,4,22,7,22,9],1.5);
 L([14,4,16,4,19,7,19,9],1.5);L([13,7,14,7,16,9,16,10],1.5);
});
make('contacts',()=>{
 frame(4,2,18,21,2,5);
 frame(3,1,18,21,2,(x,y,u)=>y<3?0:y>19||x===19?5:x===4||x===18||y===19?3:x===17||y===18?1:0);
 v(6,3,19,3,.5);
 for(let y of [5,10,15]){frame(1,y,6,3,0,0);r(4,y+1,2,1,3)}
 paint(disk(12.5,8,3.2));r(10,6,1,1,0);r(11,6,1,1,0);
 paint(box(8,12,10,5,2));r(8,15,10,2);r(11,11,4,2);
 r(9,18,8,1,1);r(11,20,5,.5,0);
});
make('messaging',()=>{
 const behind=union(box(7,8,16,12,3),path(15,18,21,16,21,23,19,23,14,19));
 skin(behind,(x,y,u)=>!u(0,2)||!u(2,0)?6:!u(-5,0)||!u(0,-4)?4:2);
 const front=union(box(1,2,18,14,4),path(3,12,11,14,5,19,3,19));
 skin(front,(x,y,u)=>!u(0,2)||!u(2,0)?3:!u(0,3)||!u(3,0)?2:0);
 for(let x of [5,9,13])r(x,8,2,2);
 L([4,18,7,15,9,15,14,15]);L([15,14,18,11]);r(18,6,1,6);
});
make('office',()=>{
 frame(7,2,10,6,1,3);r(9,4,6,3);
 r(3,5,3,2);r(18,5,3,2);
 frame(2,7,20,15,1,(x,y,u)=>y>18||x===20?6:x===3?1:y<15?5:4,2);
 const flap=path(1,7,2,6,22,6,23,7,23,13,14,16,10,16,1,13);
 skin(flap,(x,y,u)=>y===7?0:y>12||!u(0,2)?5:y>=11?3:y>=10?2:y>=9?1:0);
 L([1,12,10,15,13,15,22,12],1.5);
 frame(9,12,6,6,0,0);r(11,14,2,2);r(10,16,4,1,0);
 h(3,19,19,5,.5);
});
make('media',()=>{
 const top=(x,y)=>y<=14&&disk(11.5,11.5,10.3)(x,y)&&!disk(11.5,11.5,7.3)(x,y);
 skin(top,(x,y)=>x<12?1:4);
 for(const x of [1,16]){
   frame(x,12,7,9,2,metal);frame(x===1?4:16,11,4,11,1,(i,j)=>j<13?0:j>18?5:3);
   v(x===1?5:17,13,17,0,.5);
 }
 L([10,9,13,8],1.5);L([10,10,13,9]);v(10.5,10,15,8,1);v(14,8,13,8,1);
 paint(box(9,14,3,3,1));paint(box(12,12,3,3,1));r(9.5,14.5,1.5,1.5);r(12.5,12.5,1.5,1.5);
});
make('games',()=>{
 L([11,8,11,5,12,4,15,3,16,2,16,1],1.5);
 const pad=union(box(1,7,22,13,4),box(3,7,18,11,2));
 skin(pad,(x,y,u)=>!u(0,3)||!u(2,0)?5:!u(0,4)||!u(3,0)?3:!u(0,-2)||x+y<19?0:1,2);
 r(3.5,12,6,2);r(5.5,10,2,6);
 for(let [x,y] of [[15,14],[19,11]]) {paint(disk(x,y,1.5));r(x-.5,y-.5,.5,.5,0)}
 h(10,16,11);h(13,16,14);
});
make('tools',()=>{
 const wrench=union(disk(6,6,5.1),path(9,6,22,18,22,21,20,23,17,23,5,10),disk(18.5,19,3.5));
 const jaw=path(0,0,3,0,7,4,7,6,6,7,4,7,0,3);
 skin((x,y)=>wrench(x,y)&&!jaw(x,y),metal);
 L([9,8,18,17],1,0);r(18,18,2,2);r(18.5,18.5,1,1,0);
 const shaft=union(path(6,15,17,4,18,2,21,1,23,3,22,6,20,7,9,18),box(18,2,4,4,1));
 skin(shaft,(x,y)=>x+y>24?5:0);
 const handle=union(path(1,17,8,10,14,16,7,23,4,23,1,20),path(7,11,10,9,15,14,13,17));
 skin(handle,(x,y)=>x+y>=25?5:x+y>=24?3:0);
 L([8,11,13,16],1); L([4,18,8,14],1.5);r(4,20,1,1,4);
});
make('settings',()=>{
 const outer=union(disk(11.5,11.5,8.75),box(9,1,6,22),box(1,9,22,6),
  (x,y)=>abs(x-y)<=3&&x+y>=8&&x+y<=38,
  (x,y)=>abs(x+y-23)<=3&&abs(x-y)<=15);
 skin(outer,(x,y,u)=>!u(0,2)||!u(2,0)?6:!u(0,-2)||!u(-2,0)?0:y+x>30?5:y+x>19?3:2);
 paint(disk(11.5,11.5,5.7),0);
 paint(disk(11.5,11.5,5.15));paint(disk(11.5,12,3.95),0);
});
make('sms',()=>{
 frame(1,4,22,16,2,(x,y,u)=>!u(0,3)||!u(2,0)?4:(!u(0,4)||!u(3,0))?2:(x<4||x>17||y>14)?1:0,2);
 L([2,17,8,11],1.5);L([15,11,21,17],1.5);
 L([2,7,10,14,13,14,21,7],1,3);
 L([1.5,5.5,10,12.5,12.5,12.5,21,5.5],1.5,8,.5);
 for(let y=8;y<13;y++)h(y-1,y,24-y,y-7>=4?3:y>9?2:1,1);
 L([1.5,5.5,10,12.5,12.5,12.5,21,5.5],1.5,8,.5);
});
make('lora',()=>{
 for(let side of [0,1]){
  const wave=ps=>L(ps.flatMap(([x,y])=>[side?22.5-x:x,y]),1.5,8,.5);
  wave([[4,1],[2,3],[1,5],[1,9],[2,11],[4,13]]);
  wave([[7,3],[5,5],[4.5,6],[4.5,8],[5,9],[7,11]]);
 }
 L([5,21,11,7],1.5,8,.5);L([11.5,7,17.5,21],1.5,8,.5);
 L([7,15.5,16,20.5],1,8,.5);L([16,15.5,7,20.5],1,8,.5);h(8,14,15,8,1.5);
 h(3,21,20,8,1.5);skin(disk(11.5,7,3.1),(x,y)=>x+y<=18?0:4);
});
make('btchat',()=>{
 const bubble=union(box(1,2,22,17,5),box(3,3,18,15,2),path(4,14,14,16,6,22,4,22));
 skin(bubble,(x,y,u)=>!u(0,2)||!u(2,0)?5:!u(0,3)||!u(3,0)?2:!u(0,4)&&x+y>28?1:0);
 L([10.5,4,10.5,15.5,15.5,12.5,6.5,7],1.5,8,.5);
 L([10.5,4,15.5,7,6.5,12.5],1.5,8,.5);
});
make('espnow',()=>{
 for(let x of [1,15]){
   frame(x+2,2,3,9,0,3);r(x+3,3,1,1,0);r(x+3,5,1,3,1);
   frame(x,8,8,14,1,(i,j)=>j>18?5:metal(i,j,(dx,dy)=>box(x,8,8,14,1)(i+dx,j+dy)),2);
   r(x+1.5,10,5,5);r(x+2.5,11,3,3,(i,j)=>i+j>x+17?3:0);
   for(let k=0;k<3;k++)r(x+1.5+2*k,16,1,1.5);
   r(x+2,18.5,4,1);
 }
 L([8,5,10,3,13,3,15,5],1.5);
 L([10,7,11,6,12,6,13,7]);
 L([10,12,10.5,13,10.5,14,10,15],1.5,8,.5);L([12,11,13,12,13,15,12,16],1.5,8,.5);
});
make('library',()=>{
 const book=union(box(1,6,22,15),box(9,18,6,4,1));
 skin(book,(x,y,u)=>y>=19?6:3);
 for(let side of [0,1]){
  const page=(x,y)=>{let i=side?23-x:x;
   return i>=2&&i<=11&&y>=(i===11?5:i===2||i===10?4:3)&&y<=(i===11?19:i===2||i===10?18:17)};
  skin(page,(x,y,u)=>y===16||!u(0,2)?3:(x===10||x===13)?2:0);
  for(let y of [7,10,13]){
   r(4+side*10,y,6,1);

  }
 }
 h(9,20,14,6);v(11.5,5,19,8,1);
});
make('calc',()=>{
 frame(4,1,16,22,2,(x,y,u)=>!u(0,3)||!u(2,0)?6:!u(-2,0)||y<9?0:2,2);
 frame(6,3,12,6,0,(x,y)=>x+y>20?4:x+y>18?2:x+y>16?1:0);
 L([7,5.5,8.5,4],.5,3,.5);
 for(let y of [10,14,18])for(let x of [6,9,12,15]){
   r(x,y,2.5,2.5);r(x+.5,y+.5,1.5,1,x===15?3:0);
 }
 r(15,14,2.5,6.5);r(15.5,14.5,1.5,4.5,4);
});
make('calendar',()=>{
 frame(2,3,20,19,2,(x,y,u)=>y<7?(x+y<14?2:4):paper(x,y,u));
 h(2,7,21,8,1.5);
 for(let x of [6,15])frame(x,1,3,5,1,(i,j)=>j<4?0:3);
 stamp(6,10,['XXXX.','...XX','...XX','.XXX.','...XX','...XX','XXXX.']);
 stamp(12,10,['..XX.','.XXX.','X.XX.','..XX.','..XX.','..XX.','XXXXX']);
 r(16,17,6,5,0);L([16,21,16,17,21,17],1);
 for(let y=18;y<21;y++)h(17,y,37-y,2);
 L([16,21,21,17],1,8,.5);
});
make('tasks',()=>{
 frame(3,3,18,20,2,(x,y,u)=>!u(2,0)||y>19?5:2,2);
 frame(5,5,14,15,0,(x,y,u)=>x+y>=34?4:x+y>=32?2:x+y>=30?1:0);
 skin(union(box(7,3,10,5,1),box(9,1,6,5,2)),(x,y)=>y===6?3:0);
 r(11,3,2,2);
 L([7,12,10,15,15,10],2);
});
make('player',()=>{
 frame(4,1,16,22,2,(x,y,u)=>y<9||x+y<19?metal(x,y,u):!u(0,3)||!u(2,0)?6:x+y<26?2:4,2);
 r(6,3,12,8);L([7,5,8,4],1,0);L([7,7,10,4],.5,0,.5);
 [1,2,3,4,2].forEach((n,i)=>{for(let j=0;j<n;j++)r(7+i*2,9-j*1.5,1.5,1,0)});
 skin(disk(11.5,16,4.6),(x,y)=>x+y>31?2:0);
 paint(disk(11.5,16,1.7));r(11,15.5,1,1,0);
});
make('stream',()=>{
 L([3,8,3,7,17,2],2);
 L([4,7.5,17,2.5],.5,0,.5);skin(disk(18,3,2.2),0);
 r(16,6.5,4,2);
 frame(1,8,22,14,2,(x,y,u)=>!u(0,3)||!u(2,0)?5:y===9||x===2?0:y<14?1:3,2);
 r(3,10,17,2);r(4,10.5,15,1,0);r(13,10,.5,2);
 for(let y of [14,16,18])h(3,y,12);
 skin(disk(17,16,3.5),(x,y)=>x+y>34?5:x+y>32?2:0);
 L([17,16,19,14]);
});
make('notes',()=>{
 const sheet=(x,y)=>box(2,2,17,20,1)(x,y)&&x-y<=12;
 skin(sheet,(x,y,u)=>y===20||x===17?4:x+y>=32?2:0);
 L([13,2,13,7,18,7]); r(14,6,3,1,3);v(3,8,19,1);
 h(5,6,10);h(5,9,14);h(5,12,10);h(5,15,7);
 const pencil=union(path(7,21,8,16,19,5,23,9,12,20),box(18,6,5,5,1));
 skin(pencil,(x,y)=>x+y>=28?5:x+y===27?3:0);
 L([16,8,20,12],1.5);L([17,7,21,11],1,4);L([9,15,13,19]);r(8,18,2,2);
});
make('files',()=>{
 frame(2,5,20,14,2,4);
 frame(5,3,15,14,1,paper);
 h(8,6,16);h(8,8,14);
 const folder=union(box(1,10,22,12,2),box(1,9,11,8,1));
 skin(folder,(x,y,u)=>!u(0,3)||!u(2,0)?6:!u(-2,0)||y<12?0:x+y>30?5:x+y>=24?4:x+y>20?2:1,2);
 h(3,11,10,0);h(4,12,6,0);
});
make('steps',()=>{
 const sole=['...XXX...','.XX0X0XX.','.X0XXX0X.','XX00000XX','X00XXX00X','X0XX0XX0X','XX00000XX','X00XXX00X','X0XX0XX0X','XX0000XX.','.X0XX0XX.','.XXXXXX..','.........','.XX0XXX..','.XX0XXX..','.X000XX..','.XX0XXX..','..XXXX...'];
 stamp(2,1,sole);
 const right=sole.map((s,i)=>'.'.repeat(i<3?2:i<10?1:0)+s.split('').reverse().join(''));
 stamp(12,5,right);
});
make('navigation',()=>{
 skin(disk(11.5,3.5,3.05),0);
 skin(disk(11.5,12.5,10.2),(x,y,u)=>!u(0,2)||!u(2,0)?5:1);
 skin(disk(11.5,12.5,8.4),(x,y)=>x+y>32?2:x+y>30?1:0);
 r(11,5,2,2);r(11,19,2,2);r(4,12,2,2);r(18,12,2,2);
 paint(union(path(17.5,7,14,15,6.5,19,9,10),disk(11.5,12.5,2.5)));
 L([6,18,17,7]);L([11,12,15,9],1,0);r(11,12,2,2,0);r(11.5,12.5,1,1,8);
});
make('ssh',()=>{
 frame(3,17,18,5,1,(x,y)=>y===20?4:0);
 frame(1,3,22,16,2,(x,y,u)=>y===17||x===21?4:!u(0,3)?1:0);
 r(3,5,18,11);L([5.5,7,8.5,10,5.5,13],1.5,0);h(11,13,16,0,1.5);L([19,6,19,8],.5,3);r(4,16,6,.5,2);
 r(16,19,3,1);r(14,19,1,1);
});
make('rss',()=>{
 frame(2,2,20,20,3,(x,y,u)=>!u(-2,0)||!u(0,-2)?3:!u(0,3)||!u(2,0)?7:6,2);
 for(let n of [12,7]){
  const curve=(x,y)=>x>=5&&y<=17&&disk(5.5,16.5,n)(x,y)&&!disk(5.5,16.5,n-3)(x,y);
  paint(curve,0);
 }
 paint(disk(6.5,15.5,1.95),0);
});
// Additional Bothy applications and the three games.
make('lxmf',()=>{
 // Sealed letter and padlock, isolated by a paper keyline.
 frame(1,4,20,15,2,(x,y,u)=>!u(0,3)?4:x<5||x+y>20?2:0,2);
 L([2,16,8,11],1);
 L([2,5,10,12,11,12,19,5],1.5);
 L([6,6,9,9,12,9,15,6],1,2);
 paint(union(box(10,12,14,12,2),box(12,7,10,10,3)),0);
 frame(13,8,8,9,2,1);frame(15,10,4,6,1,0);
 frame(11,13,12,10,2,(x,y,u)=>y<15?0:y<17&&x<20?1:y<20?3:5,2);
 paint(disk(16.5,16,1.3));r(16,16,2,3);
});
make('rrc',()=>{
 // Hashtag in an emphatic room bubble.
 const m=union(box(1,2,22,17,4),path(11,16,20,16,20,23,18,23));
 skin(m,(x,y,u)=>!u(-2,0)||!u(0,-2)?3:(x+y<14?6:8));
 L([10,4.5,8,15],1.5,0,.5);L([15,4.5,13,15],1.5,0,.5);
 h(7,7,18,0,1.5);h(6,12,17,0,1.5);
});
make('mesh',()=>{
 const nodes=[[11.5,4.5],[4.5,17.5],[18.5,17.5]];
 L([4,17,11,4,18,17,4,17],2);
 for(let [x,y] of nodes)L([x-.5,y-.5,11,12],1.5);
 for(let [x,y] of nodes){
    skin(disk(x,y,3.8),(i,j)=>i+j<x+y?0:i+j<x+y+2?2:5);
    r(x-.5,y-.5,2,2);
 }
 paint(disk(11.5,12.5,2.4));r(11,12,2,2,0);
});
make('trail',()=>{
 // The head and tail share a continuous light side.
 const tube=union(box(1,5,14,6,2),box(1,5,6,12,2),box(1,12,16,6,2),box(12,12,6,10,2),box(12,17,10,5,2));
 skin(tube,(x,y,u)=>!u(0,2)?6:!u(-2,0)?1:!u(0,-2)?0:3);
 for(let x of [3,7,11,15])r(x,14,1,1,8);
 frame(8,3,9,8,2,(x,y,u)=>y>7?4:x+y<=17?0:1);
 r(13,5,2,2);r(13,5,.5,.5,0);
 h(14,8,16);
 r(18,8,2,1);r(19,7,1,1);r(19,9,1,1);
 skin(disk(20.5,3.5,2.15),3);r(20,3,1,1,0);
});
make('rebound',()=>{
 for(let j=0;j<2;j++)for(let i=0;i<3;i++){
   if(j===1&&i===1)continue;
   frame(1+i*7.5,2+j*5,7,4,0,j?0:4);
 }
 frame(5,18,14,4,1,(x,y)=>y===19?0:4);
 skin(disk(13,14,2.2),2);
 r(12,13,1,1,0);r(10,10,1.5,1.5);r(8.5,8.5,1,1);
});
make('stack',()=>{
 function tile(x,y,t){
  r(x,y,5,5);r(x+1,y+1,3,3,t);
  h(x+.5,y+.5,x+3.5,0,.5);v(x+.5,y+1,y+3.5,0,.5);
  r(x+4,y+.5,.5,4,5);r(x+.5,y+4,4,.5,5);
 }
 for(let [i,j] of [[0,0],[1,0],[2,0],[1,1]])tile(2+i*5,1+j*5,2);
 for(let [i,j] of [[0,0],[1,0],[3,0],[0,1],[1,1],[2,1],[3,1]])tile(2+i*5,13+j*5,i<2?4:1);
});
module.exports={icons,slugs,display,names};
