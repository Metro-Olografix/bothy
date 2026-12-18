'use strict';
// Pixel masters for the T-Deck Pro. Coordinates live in the glyph, never the screen.
// Bit 1 is ink. The 16px and 32px masks are independent optical sizes.
const status = {}, quick = {}, bonus = {};
const blank = (n=16) => Array.from({length:n}, () => Array(n).fill(0));
const copy = p => p.map(row => row.slice());
function ink(p,x,y,c=1) {
  if(y<0||x<0||y>=p.length||x>=p.length) throw Error(`Out of range: ${x},${y}`);
  const v = {'#':1, '.':0, o:!(x%2||y%2), '+':(x^y)&1, d:x%2||y%2};
  p[y][x] = Number(v[c] ?? c);
}
function box(p,l,t,r,b,c=1){
  for(let y=t;y<=b;y++)for(let x=l;x<=r;x++)ink(p,x,y,c);
}
function art(lines,n=16,s=1,x0=0,y0=0,p=blank(n)){
  lines.forEach((line,j)=>{
    for(let i=0;i<line.length;i++) if(line[i]!==' '){
      let x=x0+i*s,y=y0+j*s;
      box(p,x,y,x+s-1,y+s-1,line[i]);
    }
  });
  return p;
}
function mirror(p){
  let n=p.length;
  for(let y=0;y<n;y++)for(let x=0;x<n/2;x++)p[y][n-1-x]=p[y][x];
  return p;
}
function off(p,clearance=3) {
  const dst=copy(p), s=p.length/16;
  for(let y=0;y<p.length;y++)for(let x=0;x<p.length;x++){
    let w=Math.abs(x-y), h=x+y;
    if(w<=(s===2?5:clearance)&&h>=s&&h<=2*p.length-2-s)dst[y][x]=Number(w<=s);
  }
  return dst;
}
function bars(n){
  const p=blank();
  for(let i=0;i<4;i++) box(p,4*i,i<n?[10,7,4,1][i]:13,4*i+2,14);
  return p;
}
for(let n=1;n<4;n++)status[0xe130+n]=bars(n);
status[0xe120]=bars(4);
const wifi16=mirror(art([
  '        ',
  '     ###',
  '   #####',
  ' ###    ',
  '###     ',
  '#    ###',
  '   #####',
  '  ###   ',
  '  #     ',
  '      ##',
  '     ###',
  '     #  ',
  '        ',
  '       #',
  '       #',
]));
status[0xe122]=wifi16;
status[0xe124]=mirror(art([
  '   #    ',
  '  ##    ',
  ' ##  #  ',
  ' #  #   ',
  '##  #  #',
  '## #  ##',
  '## #  ##',
  ' #  #  #',
  ' ## #  #',
  '  #  # #',
  '      ##',
  '     ## ',
  '     ###',
  '    ##  ',
  '    ##  ',
  '   ###  ',
]));
status[0xe126]=art([
  '                ',
  '       ##       ',
  '       ##       ',
  '      ####      ',
  '      ####      ',
  '     ######     ',
  '     ## ###     ',
  '    ### ####    ',
  '    ##  ####    ',
  '   ###  #####   ',
  '   ##   #####   ',
  '  #####  #####  ',
  '  ####    ####  ',
  ' ###        ### ',
  ' ##          ## ',
]);
status[0xe128]=art([
  '      ##        ',
  '      ###       ',
  '      ####      ',
  '  ##  ## ##     ',
  '  ### ##  ##    ',
  '   ##### ###    ',
  '    #######     ',
  '     #####      ',
  '     #####      ',
  '    #######     ',
  '   ##### ###    ',
  '  ### ##  ##    ',
  '  ##  ## ##     ',
  '      ####      ',
  '      ###       ',
  '      ##        ',
],16,1,1);
status[0xe12a]=art([
  '      #######   ',
  '     #########  ',
  '    ### # # ##  ',
  '   #### # # ##  ',
  '  ##### # # ##  ',
  '  ############  ',
  '  ############  ',
  '  ##        ##  ',
  '  ##        ##  ',
  '  ##        ##  ',
  '  ##        ##  ',
  '  ##  ####  ##  ',
  '  ##        ##  ',
  '  ############  ',
  '  ############  ',
  '   ##########   ',
]);
status[0xe12c]=art([
  '                ',
  '       ##    #  ',
  '      ###    ## ',
  '     ####     # ',
  '    #####  #  ##',
  ' ########  ##  #',
  ' ########   #  #',
  ' ########   #  #',
  ' ########   #  #',
  ' ########   #  #',
  ' ########  ##  #',
  '    #####  #  ##',
  '     ####     # ',
  '      ###    ## ',
  '       ##    #  ',
]);
for(let i=0xe120;i<0xe12e;i+=2)status[i+1]=off(status[i],i===0xe126||i===0xe128 ? 2 : 3);
// Clear any small fragments left in the white diagonal cut.
box(status[0xe125],8,4,9,5,0);
box(status[0xe125],4,8,4,8,0);


// Large controls. Dark outlines, stepped two-pixel construction, and
// native one-pixel patterns for the side planes and reflected light.
const lte=blank(32);
for(let i=0;i<4;i++){
  const x=1+i*8,y=[22,16,9,2][i];
  box(lte,x,y,x+5,29);
  box(lte,x+2,y+2,x+3,27,'.');
  box(lte,x+2,y+5,x+3,27,'+');
  box(lte,x+2,26,x+3,27,'d');
}
quick[0xe120]=lte;
const wifi=blank(32);
const wave=(x,y,bends)=>{
  bends.forEach((rise,i)=>{
    const l=x+i*2, t=y+rise;
    box(wifi,l,t,l+1,t+4);
    box(wifi,l,t+1,l+1,t+1,'.');
    box(wifi,l,t+2,l+1,t+3,'+');
    if(i===0)box(wifi,l,t,l,t+4);
    if(i>0){
      const py=y+bends[i-1];
      if(t<py){
        box(wifi,l,t,l,py);
        box(wifi,l-1,t+4,l-1,py+4);
      }
    }
  });
};
wave(0,2,[6,4,3,2,1,1,0,0]);wave(4,10,[4,2,1,1,0,0]);wave(8,18,[2,1,0,0]);
box(wifi,13,26,15,28);
box(wifi,14,25,15,29);
box(wifi,14,26,15,27,'.');
box(wifi,14,28,15,28,'+');
quick[0xe122]=mirror(wifi);
const tower=blank(32);
// Concentric stepped wavefronts and a two-brace antenna mast.
[6,5,4,3,2,2,1,1,1,1].forEach((x,y)=>{
  for(let t of [y+1,19-y])box(tower,x-1,t,x+1,t);
});
[9,8,7,6,6,6].forEach((x,y)=>{
  for(let t of [y+5,15-y])box(tower,x,t,x+1,t);
});
box(tower,14,7,15,13); box(tower,12,8,15,12);
box(tower,14,9,15,11,'.');box(tower,14,11,15,11,'+');
box(tower,14,14,15,17);
for(let y=17;y<=29;y++){
  const x=13-Math.floor((y-17)*.48);
  box(tower,x,y,x+2,y);
  ink(tower,x+1,y,'+');
}
for(let y=21;y<=22;y++)box(tower,12,y,15,y);
for(let y=26;y<=27;y++)box(tower,10,y,15,y);
box(tower,6,29,11,30);
quick[0xe124]=mirror(tower);
quick[0xe126]=art([
  '       ##       ',
  '       ##       ',
  '      #.d#      ',
  '      #.d#      ',
  '     #..dd#     ',
  '     #..dd#     ',
  '    #...+dd#    ',
  '    #..o+dd#    ',
  '   #...o++dd#   ',
  '   #..oo++dd#   ',
  '  #...o+o++dd#  ',
  '  #..o+##++dd#  ',
  ' #.oo##  ##+dd# ',
  ' #o##      ##d# ',
  ' ##          ## ',
],32,2,0,1);
const bt=blank(32);
// The rune is cut on two mirrored diagonals, not a rescaled small mask.
for(let y=0;y<16;y++){
  for(let x=0;x<32;x++){
    const a=x>=13&&x<=17&&y>=1;
    const b=x>=14&&x<=25&&Math.abs((x-15)*.85+1.5-y)<2.7;
    const c=x>=5&&x<=25&&Math.abs((25-x)*.8+9-y)<2.7;
    const d=x>=5&&x<=16&&Math.abs((x-5)*.8+8-y)<2.7;
    if(a||b||c||d)ink(bt,x,y);
    if(a&&x===15&&y>2)ink(bt,x,y,'.');
    if(b&&x<24&&x>=16&&Math.abs((x-15)*.85+1.5-y)<.7)ink(bt,x,y,'+');
    if(c&&x<24&&x>6&&Math.abs((25-x)*.8+9-y)<.7)ink(bt,x,y,'.');
    if(d&&x>6&&x<15&&Math.abs((x-5)*.8+8-y)<.7)ink(bt,x,y,'.');
    bt[31-y][x]=bt[y][x];
  }
}
quick[0xe128]=bt;
quick[0xe12a]=art([
  '      #######   ',
  '     #....oo+#  ',
  '    #..#.#.#d#  ',
  '   #..o#o#o#d#  ',
  '  #..oo#o#o#d#  ',
  '  #.oo+++++dd#  ',
  '  #.########d#  ',
  '  #.#......#d#  ',
  '  #.#......#d#  ',
  '  #.#.####.#d#  ',
  '  #o#......#d#  ',
  '  #+#.##...#d#  ',
  '  #+#......#d#  ',
  '  #+########d#  ',
  '  #dddddddddd#  ',
  '   ##########   ',
],32,2);
quick[0xe12c]=art([
  '                ',
  '       ##       ',
  '      #.#       ',
  '     #..#       ',
  '    #..o#       ',
  ' ###..oo#       ',
  '#..#..oo#       ',
  '#.o#oo++#       ',
  '#++#++++#       ',
  '#dd#++dd#       ',
  ' ###dddd#       ',
  '    #ddd#       ',
  '     #dd#       ',
  '      #d#       ',
  '       ##       ',
],32,2);
[23,24,25,26,27,27,28,28,29,29,29,29,29].forEach((x,y)=>{
  for(let t of [y+3,28-y])box(quick[0xe12c],x,t,x+2,t);
});
[20,21,22,22,23,23,23].forEach((x,y)=>{
  for(let t of [y+9,22-y])box(quick[0xe12c],x,t,x+2,t);
});
for(let i=0xe120;i<0xe12e;i+=2)quick[i+1]=off(quick[i]);
// Resolve the fragments next to each cut. Keep the 2px radio waves legible.
ink(quick[0xe125],7,1,0);
box(quick[0xe125],6,12,7,13,0);
box(quick[0xe125],7,13,7,14);box(quick[0xe125],8,14,9,15);
ink(quick[0xe127],22,28,0);
ink(quick[0xe127],27,21,0);
ink(quick[0xe129],25,19,0);
const unavailable=blank(32);
for(let y=0;y<32;y++)for(let x=0;x<32;x++)if(x%8>0&&x%8<7&&y>=[22,16,9,2][Math.floor(x/8)]&&y<=29)ink(unavailable,x,y,'+');
art([
  '    ........    ',
  '  ............  ',
  ' ...########... ',
  ' ..##########.. ',
  '..############..',
  '..############..',
  '..############..',
  '..##........##..',
  '..##........##..',
  '..############..',
  '..############..',
  '..############..',
  ' ..##########.. ',
  ' ...########... ',
  '  ............  ',
  '    ........    ',
],32,1,16,16,unavailable);
quick[0xe140]=unavailable;

// Auxiliary 16px masks. These are isolated assets with no assigned PUA slot.
for(const [n,key] of ['empty','quarter','half','three','full'].entries()){
  const p=blank();
  box(p,0,3,14,12);box(p,1,4,13,11,0);box(p,15,6,15,9);
  for(let j=0;j<n;j++)box(p,2+3*j,5,3+3*j,10);
  bonus['battery_'+key]=p;
}
bonus.charging=art([
  '         ##',
  '        ###',
  '       ###',
  '      ####',
  '     ####',
  '    #####',
  '   ###########',
  '  ############',
  '  ###########',
  '       #####',
  '       ####',
  '      ####',
  '      ###',
  '     ###',
  '     ##',
  '     #',
]);
bonus.bell=art([
  '       ##       ',
  '      ####      ',
  '     ######     ',
  '    ##  ####    ',
  '   ##    ####   ',
  '   ##   +####   ',
  '   ##   +####   ',
  '   ##   +####   ',
  '   ##   +####   ',
  '  ##   +######  ',
  ' ##   +######## ',
  ' ##          ## ',
  ' ############## ',
  '  ############  ',
  '      ####      ',
  '       ##       ',
]);
bonus.bell_off=off(bonus.bell);
bonus.call=art([
  '  ####          ',
  ' ##  ##         ',
  ' ##  ##         ',
  ' ##  ##         ',
  ' ## +##         ',
  ' ##+##          ',
  ' ##+##          ',
  '  ##+##         ',
  '  ##++##        ',
  '   ##++##  ###  ',
  '    ##++#### ## ',
  '     ##++##  ## ',
  '      ##++   ## ',
  '       ###+++## ',
  '         #####  ',
]);
bonus.call_in=art([
  '      ##',
  '     ###',
  ' ## ### ',
  ' #####  ',
  ' ####   ',
  ' ###### ',
  ' ###### ',
],16,1,8,0,copy(bonus.call));
bonus.call_out=art([
  '  ######',
  '  ######',
  '    ####',
  '   #####',
  '  ### ##',
  ' ###    ',
  ' ##     ',
],16,1,8,0,copy(bonus.call));
bonus.call_missed=art([
  ' ##   ##',
  ' ### ###',
  '  ##### ',
  '   ###  ',
  '  ##### ',
  ' ### ###',
  ' ##   ##',
],16,1,8,0,copy(bonus.call));
bonus.wifi_weak=copy(wifi16);bonus.wifi_mid=copy(wifi16);
box(bonus.wifi_weak,0,0,15,8,0);
box(bonus.wifi_mid,0,0,15,4,0);ink(bonus.wifi_mid,0,5,0);ink(bonus.wifi_mid,15,5,0);
const padlock=art([
  '      ####      ',
  '     ######     ',
  '    ##    ##    ',
  '    ##    ##    ',
  '    ##    ##    ',
  '    ##    ##    ',
  '   ##########   ',
  '  ############  ',
  '  #####  #####  ',
  '  ####    ####  ',
  '  #####  #####  ',
  '  #####  #####  ',
  '  #####  #####  ',
  '  ############  ',
  '   ##########   ',
]);
bonus.lock=padlock;
bonus.unlock=copy(padlock);
box(bonus.unlock,0,0,15,5,0);
art([
  '  ####  ',
  ' ###### ',
  '##    ##',
  '##    ##',
  '      ##',
  '      ##',
],16,1,1,0,bonus.unlock);
bonus.power=mirror(art([
  '       #',
  '       #',
  '   ##  #',
  '  ###  #',
  ' ##    #',
  ' ##    #',
  '##     #',
  '##     #',
  '##     #',
  '##      ',
  ' ##     ',
  ' ##     ',
  '  ##    ',
  '   ###  ',
  '    ####',
  '      ##',
]));
bonus.mic=mirror(art([
  '      ##',
  '     ###',
  '     ## ',
  '     ###',
  '     ## ',
  '     ###',
  '  ## ## ',
  '  ## ###',
  '  ##  ##',
  '  ##    ',
  '   ##   ',
  '    ####',
  '     ###',
  '       #',
  '    ####',
  '    ####',
]));
bonus.mic_off=off(bonus.mic);
bonus.play=art([
  '                ',
  '   ##           ',
  '   ####         ',
  '   ######       ',
  '   ########     ',
  '   ##########   ',
  '   ###########  ',
  '   ############ ',
  '   ############ ',
  '   ###########  ',
  '   ##########   ',
  '   ########     ',
  '   ######       ',
  '   ####         ',
  '   ##           ',
]);
bonus.pause=blank();box(bonus.pause,3,2,6,13);box(bonus.pause,9,2,12,13);
bonus.stop=blank();box(bonus.stop,2,2,13,13);
module.exports={status,quick,bonus};
