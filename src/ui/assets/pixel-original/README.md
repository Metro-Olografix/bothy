# Native Bothy Pixel artwork
This folder preserves the supplied monochrome native PBM artwork (all 84
images), the author's source-generator JS and original index/instructions.
The shipped firmware compiles 62 glyphs from ../pixel-ink.json; the 22 reserve
glyphs are kept as source and are intentionally not linked into the app.
The CSV also names PNG previews present in the original distribution; the
PBM files here are the native source images. No scaling/dithering is applied
by the firmware. See scripts/check-pixel-icons.py and check-packed-ink.py.
