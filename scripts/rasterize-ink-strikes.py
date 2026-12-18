#!/usr/bin/env python3
"""Bake native, monochrome-hinted Open Sans strikes (Pillow + FreeType + fontTools)."""
from pathlib import Path
from PIL import Image, ImageFont
from fontTools.ttLib import TTFont
import hashlib
import sys

root=Path(__file__).resolve().parents[1]
base=Path(sys.argv[1]) if len(sys.argv)>1 else Path('/usr/share/fonts/truetype/open-sans')
ranges=list(range(32,127))+list(range(160,256))+[0x2013,0x2014,0x2018,0x2019,0x201c,0x201d,0x2022,0x2026,0x20ac]
roles=[('small','Semibold',15),('body','Semibold',17),('emphasis','Bold',17),('title','Bold',20),('clock','Semibold',52)]
for name,weight,size in roles:
 p=base/f'OpenSans-{weight}.ttf'
 # BASIC requests FreeType monochrome hinting and integer advance widths;
 # use the same mode for the bitmap and its metrics, never grayscale advances.
 f=ImageFont.truetype(str(p),size,layout_engine=ImageFont.Layout.BASIC)
 asc,desc=f.getmetrics()
 chars=list(map(ord,'0123456789:-')) if name=='clock' else ranges
 cmap=TTFont(p).getBestCmap(); chars=[c for c in chars if c in cmap]
 out=['STARTFONT 2.1', f'FONT -bothy-ink-{name}-medium-r-normal--{size}-0-0-0-p-0-iso10646-1',f'SIZE {size} 72 72',f'FONTBOUNDINGBOX {size*2} {asc+desc} 0 {-desc}','STARTPROPERTIES 2',f'FONT_ASCENT {asc}',f'FONT_DESCENT {desc}','ENDPROPERTIES',f'CHARS {len(chars)}']
 tabular=max(int(f.getlength(str(d),mode='1')) for d in range(10))
 for cp in chars:
  c=chr(cp)
  mask,(l,t)=f.getmask2(c,mode='1',anchor='ls')
  adv=max(1,int(f.getlength(c,mode='1')))
  w,h=mask.size
  if w and h:
   im=Image.new('1',(w,h)); im.putdata([int(x>0) for x in mask])
   box=im.getbbox()
  else: box=None
  if box:
   x,y,x2,y2=box; im=im.crop(box); l+=x; t+=y; w,h=im.size
  else:
   im=Image.new('1',(1,1),0);l=t=0;w=h=1
  if name=='clock' and c.isdigit():
   l+=(tabular-adv)//2;adv=tabular
  out.extend([f'STARTCHAR U{cp:04X}',f'ENCODING {cp}',f'SWIDTH {round(adv*1000/size)} 0',f'DWIDTH {adv} 0',f'BBX {w} {h} {l} {-t-h}','BITMAP'])
  for y in range(h):
   bits=''.join('1' if im.getpixel((x,y)) else '0' for x in range(w));bits=bits.ljust((w+7)//8*8,'0');out.append(f'{int(bits,2):0{len(bits)//4}X}')
  out.append('ENDCHAR')
 out.append('ENDFONT')
 (root/'src/ui/assets/ink-strikes'/f'{name}.bdf').write_text('\n'.join(out)+'\n')
 print(name,asc,desc,len(chars),hashlib.sha256(p.read_bytes()).hexdigest())
