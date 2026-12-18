#!/usr/bin/env python3
"""Generate alternative native 1-bit font strikes from licensed, pinned local originals.
The FON is parsed offline only, never on the device. Source hashes in licenses/INK-FONTS.md.
Usage: python scripts/rasterize-alternate-fonts.py /path/to/inputs
"""
from pathlib import Path
from PIL import Image, ImageFont
from fontTools.ttLib import TTFont
import struct
import sys
import hashlib

root=Path(__file__).resolve().parents[1]
base=Path(sys.argv[1])
dest=root/'src/ui/assets/ink-strikes'
chars=list(range(32,127))+list(range(160,256))+[0x2013,0x2014,0x2018,0x2019,0x201c,0x201d,0x2022,0x2026,0x20ac]
clock=list(map(ord,'0123456789:-'))

def write_bdf(name,size,asc,desc,glyphs):
    out=['STARTFONT 2.1', f'FONT -bothy-ink-{name}-medium-r-normal--{size}-0-0-0-p-0-iso10646-1',f'SIZE {size} 72 72',f'FONTBOUNDINGBOX {size*2} {asc+desc} 0 {-desc}','STARTPROPERTIES 2',f'FONT_ASCENT {asc}',f'FONT_DESCENT {desc}','ENDPROPERTIES',f'CHARS {len(glyphs)}']
    for cp,(adv,l,t,im) in sorted(glyphs.items()):
        box=im.getbbox()
        if box:
            x,y,x2,y2=box;im=im.crop(box);l+=x;t+=y
        else:
            im=Image.new('1',(1,1));l=t=0
        w,h=im.size
        out.extend([f'STARTCHAR U{cp:04X}',f'ENCODING {cp}',f'SWIDTH {round(adv*1000/size)} 0',f'DWIDTH {adv} 0',f'BBX {w} {h} {l} {-t-h}','BITMAP'])
        for y in range(h):
            bits=''.join('1' if im.getpixel((x,y)) else '0' for x in range(w))
            bits=bits.ljust((w+7)//8*8,'0');out.append(f'{int(bits,2):0{len(bits)//4}X}')
        out.append('ENDCHAR')
    out.append('ENDFONT')
    (dest/f'{name}.bdf').write_text('\n'.join(out)+'\n')
    print(name,len(glyphs))

def outline(prefix,roles):
    for role,filename,size in roles:
        p=base/filename
        f=ImageFont.truetype(str(p),size,layout_engine=ImageFont.Layout.BASIC)
        asc,desc=f.getmetrics()
        cmap=TTFont(p).getBestCmap();glyphs={}
        tabular=max(int(f.getlength(str(d),mode='1')) for d in range(10))
        for cp in clock if role=='clock' else chars:
            if cp not in cmap:continue
            c=chr(cp);mask,(l,t)=f.getmask2(c,mode='1',anchor='ls')
            adv=max(1,int(f.getlength(c,mode='1')))
            im=Image.new('1',mask.size) if all(mask.size) else Image.new('1',(1,1))
            if all(mask.size):im.putdata([int(x>0) for x in mask])
            if role=='clock' and c.isdigit():l+=(tabular-adv)//2;adv=tabular
            glyphs[cp]=(adv,l,t,im)
        write_bdf(prefix+'_'+role,size,asc,desc,glyphs)

# Exact ProgCleanCo (NE/FON Windows 2.0 raster resource). No Unicode cmap is
# exposed by FreeType for this OEM-tagged FON. The actual character artwork
# is CP1252 (0x80 Euro, 0xA3 pound, 0xE9 e acute); exclude missing-box glyphs.
def prog():
    p=(base/'ProggyCleanConsole.fon').read_bytes()
    u16=lambda v,o:struct.unpack_from('<H',v,o)[0]
    u32=lambda v,o:struct.unpack_from('<I',v,o)[0]
    assert p[:2]==b'MZ'
    ne=u32(p,60);assert p[ne:ne+2]==b'NE'
    r=ne+u16(p,ne+0x24);shift=u16(p,r);r+=2
    resources=[]
    while u16(p,r):
        typ,count=u16(p,r),u16(p,r+2);r+=8
        for _ in range(count):
            off,n=u16(p,r)<<shift,u16(p,r+2)<<shift;r+=12
            if typ==0x8008:resources.append(p[off:off+n])
    assert len(resources)==1
    f=resources[0]
    assert u16(f,0)==0x200 and b'ProgCleanCo' in f
    ascent,height=u16(f,74),u16(f,88);first,last=f[95],f[96]
    assert (ascent,height,first,last)==(10,13,0,255)
    bitmaps={}
    for c in range(first,last+1):
        w,o=struct.unpack_from('<HH',f,118+4*(c-first))
        assert w==7 and o+height*((w+7)//8)<=len(f)
        im=Image.new('1',(w,height))
        for y in range(height):
            for x in range(w):im.putpixel((x,y),int(bool(f[o+(x//8)*height+y]&(128>>(x%8)))))
        bitmaps[c]=im
    replacement={bitmaps[c].tobytes() for c in (0,1,127,129,141,143,144,157)}
    # Restore the original native bitmap. Only integer magnification is
    # allowed. Emphasis gets a dedicated native-pixel weight strike.
    # Add a pixel on the right only on vertical strokes where two white pixels
    # remain; retain original counters, accents and all character advances.
    def bold_native(im):
        out=im.copy(); w,h=im.size
        for y in range(1,h-1):
            for x in range(0,w-2):
                if im.getpixel((x,y)) and (im.getpixel((x,y-1)) or im.getpixel((x,y+1))) and not im.getpixel((x+1,y)) and not im.getpixel((x+2,y)):
                    out.putpixel((x+1,y),1)
        return out
    for variant,scales in [('compact',(1,1,1,1)),('',(1,1,1,2)),('large',(1,2,2,2))]:
        for role,scale in zip(('small','body','emphasis','title'),scales):
            glyphs={}
            for cp in chars:
                try: enc=chr(cp).encode('cp1252')
                except UnicodeEncodeError:continue
                im=bitmaps[enc[0]]
                if cp not in (32,160) and (im.tobytes() in replacement or not im.getbbox()):continue
                if role in ("emphasis","title"):im=bold_native(im)
                glyphs[cp]=(7*scale,0,-ascent*scale,im.resize((7*scale,height*scale),Image.Resampling.NEAREST))
            assert set(range(32,127))<=glyphs.keys()
            write_bdf('prog_'+(variant+'_' if variant else '')+role,11*scale,ascent*scale,(height-ascent)*scale,glyphs)
    glyphs={}
    for cp in clock:
        im=bitmaps[cp].resize((28,52),Image.Resampling.NEAREST)
        glyphs[cp]=(28,0,-40,im)
    write_bdf('prog_clock',52,40,12,glyphs)

outline('atkinson',[
('small','AtkinsonHyperlegible-Bold.ttf',15),('body','AtkinsonHyperlegible-Regular.ttf',17),
('emphasis','AtkinsonHyperlegible-Bold.ttf',17),('title','AtkinsonHyperlegible-Bold.ttf',20),
('clock','AtkinsonHyperlegible-Bold.ttf',52)])
outline('mono',[
('small','DejaVuSansMono-Bold.ttf',14),('body','DejaVuSansMono.ttf',16),
('emphasis','DejaVuSansMono-Bold.ttf',16),('title','DejaVuSansMono-Bold.ttf',19),
('clock','DejaVuSansMono-Bold.ttf',48)])
# Independently hinted outline sizes; the source is the same licensed
# font, not a resized bitmap. Keep large roles within the 240px panel.
for variant,sizes in [('compact',(13,15,15,18)),('large',(17,19,19,22))]:
    for family,reg,bold in (
        ('','OpenSans-Semibold.ttf','OpenSans-Bold.ttf'),
        ('atkinson_','AtkinsonHyperlegible-Regular.ttf','AtkinsonHyperlegible-Bold.ttf'),
        ('mono_','DejaVuSansMono.ttf','DejaVuSansMono-Bold.ttf')):
        outline(family+variant,[(role,reg if role=='body' else bold,size)
            for role,size in zip(('small','body','emphasis','title'),sizes)])
prog()
for p in sorted(base.glob('*.ttf'))+list(base.glob('*.fon')):
    print(p.name,hashlib.sha256(p.read_bytes()).hexdigest())
