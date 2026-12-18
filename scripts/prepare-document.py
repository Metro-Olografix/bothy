#!/usr/bin/env python3
"""Convert a local PDF (PyMuPDF) or common text document to Bothy-readable files.
No network, no remote conversion. PDF pages preserve a 1-bit visual rendering.
Use an isolated virtual environment and trusted local documents.
"""
import argparse
from pathlib import Path
import re

p=argparse.ArgumentParser()
p.add_argument('input',type=Path)
p.add_argument('output',type=Path)
p.add_argument('--mode',choices=('text','pages'),default='text')
a=p.parse_args()
a.output.mkdir(parents=True,exist_ok=True)
name=re.sub(r'[^a-zA-Z0-9._-]+','_',a.input.stem)[:64] or 'document'
if a.input.suffix.lower()=='.pdf':
    import fitz
    with fitz.open(a.input) as doc:
        if doc.needs_pass: raise SystemExit('Encrypted PDFs are not supported')
        if a.mode=='text':
            with (a.output/(name+'.txt')).open('x',encoding='utf-8') as out:
                for page in doc: out.write(page.get_text()+'\n\n')
        else:
            from PIL import Image,ImageOps
            for n,page in enumerate(doc,1):
                scale=min(224/page.rect.width,240/page.rect.height)
                pix=page.get_pixmap(matrix=fitz.Matrix(scale,scale),colorspace=fitz.csGRAY,alpha=False)
                im=Image.frombytes('L',(pix.width,pix.height),pix.samples)
                im.thumbnail((224,240))
                im=ImageOps.autocontrast(im).convert('1',dither=Image.Dither.FLOYDSTEINBERG)
                with (a.output/f'{name}-{n:04d}.pbm').open('xb') as out:im.save(out,format='PPM')
else:
    if a.mode!='text':raise SystemExit('Page rendering is supported only for PDF')
    content=a.input.read_text(encoding='utf-8')
    with (a.output/(name+'.txt')).open('x',encoding='utf-8') as out:out.write(content)
