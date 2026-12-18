#!/usr/bin/env python3
"""Verify the packed pool and every metric against the generated reference C arrays.
Optionally compare the old generated asset to ensure not a single glyph has changed.
Only Python stdlib; no firmware or hardware required.
"""
import argparse
import re
import struct
import zlib
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def bytes_array(text,name):
    a=re.search(r'\b'+re.escape(name)+r'\[\]\s*=\s*\{(.*?)\};',text,re.S)
    if a is None: raise ValueError(f'Missing array: {name}')
    return bytes(int(x,16) for x in re.findall(r'0x[0-9a-fA-F]{2}',a[1]))
def descriptors(text):
    result={}
    for m in re.finditer(r'static const lv_font_fmt_txt_glyph_dsc_t (\w+)_glyphs\[\]\s*=\s*\{(.*?)\};',text,re.S):
        values=[]
        for record in re.findall(r'\{(.*?)\}',m[2]):
            if record=='0': values.append((0,0,0,0,0,0));continue
            fields=dict((k,int(v)) for k,v in re.findall(r'\.(\w+)=(-?\d+)',record))
            values.append(tuple(fields[k] for k in ('bitmap_index','adv_w','box_w','box_h','ofs_x','ofs_y')))
        result[m[1]]=values
    if not result: raise ValueError('No glyph metric arrays')
    return result
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--previous',type=Path)
    args=parser.parse_args()
    text=(ROOT/'src/ui/assets/font_ink.c').read_text()
    raw=bytes_array(text,'ink_bitmap_pool')
    packed=bytes_array(text,'ink_bitmap_packed')
    assert zlib.decompress(packed)==raw
    metrics=zlib.decompress(bytes_array(text,'ink_metrics_packed'))
    desc=descriptors(text)
    count=0
    for name, entries in desc.items():
        start=int(re.search(r'#define '+name+r'_glyphs \(ink_metrics_pool \+ (\d+)\)',text)[1])
        assert start==count
        for i,(index,advance,w,h,x,y) in enumerate(entries):
            word,width,height,ox,oy=struct.unpack_from('<IBBbb',metrics,8*(start+i))
            assert (word&0xfffff,word>>20,width,height,ox,oy)==(index,advance,w,h,x,y)
            assert index+(w*h+7)//8 <= len(raw)
            count+=1
    assert len(metrics)==8*count
    if args.previous:
        previous=args.previous.read_text()
        assert bytes_array(previous,'ink_bitmap_pool')==raw
        assert descriptors(previous)==desc
        print('Previous release: bitmap bytes and every glyph metric identical.')
    print(f'{len(desc)} native font/icon faces, {count} glyph records, {len(raw)} bitmap bytes verified; '
          f'lossless packed sizes {len(packed)} + {len(bytes_array(text,"ink_metrics_packed"))} bytes.')
if __name__=='__main__':main()
