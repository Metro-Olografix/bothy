# Bothy ink strikes (V3.6)
Raster derivatives of Open Sans SemiBold and Bold, digitized data copyright
(c) 2010–2011 Google Corporation, Apache License 2.0. The raster derivatives
are renamed Bothy Ink. See the accompanying Open-Sans-Apache-2.0.txt.
The original outline fonts are not bundled. UI icons remain independent
Bothy assets.

Inputs: Open Sans 1.11 from Debian fonts-open-sans (https://www.opensans.com/).
Exact SHA-256:
- OpenSans-Semibold.ttf: aa3b0ef53db12e3d45094030cac0e69d384e44cc5978643dd4390041cad546e2
- OpenSans-Bold.ttf: 5894a3649b213cf5b2d673b6e7a871815fd1d120fa68a463592f27db14eae323

The committed BDF strikes are the authoritative production assets.
Regenerate the C file using python3 scripts/generate-ink-fonts.py with Pillow.
Optional rerasterization: python3 scripts/rasterize-ink-strikes.py FONT_FOLDER
(uses Pillow, FreeType and fontTools; BASIC layout, monochrome hinting and
integer monochrome advance widths). No runtime font rasterizer.

## V3.7 alternative native strikes

Atkinson Hyperlegible Regular/Bold, sourced from Google Fonts' Atkinson
Hyperlegible distribution, under SIL OFL 1.1 (see Atkinson-Hyperlegible-OFL.txt).
DejaVu Sans Mono Regular/Bold, from the Debian DejaVu distribution, under
the Bitstream Vera/DejaVu terms (see DejaVu.txt). ProgCleanCo is the face name
embedded in the original ProggyCleanConsole.fon file at
https://github.com/bluescan/proggyfonts/tree/139ec08a38096161291792313ef5803fc4f0e37b/ProggyOriginal
(MIT, see ProgCleanCo-MIT.txt). The original FON is read directly as a Windows
NE/FNT resource: 7 x 13 pixel glyph cells, no TTF substitutes or grayscale
rounding. Body/small/emphasis are the exact native strike; title/clock are
integer 2x/4x nearest-neighbour derivatives. Unsupported glyphs fall back to
the Open Sans strike. Screen glyph symbols are common to all packs.

SHA-256 of offline sources:
- AtkinsonHyperlegible-Bold.ttf: 5a3b0c8cc8ca545155150b4512a1fa248298df121c50d6557e651e61fbdab92f
- AtkinsonHyperlegible-Regular.ttf: 7fb917c89019896d0b52ee84b7cbb3304c18cb90b19a62f5e32712bd23e97669
- DejaVuSansMono-Bold.ttf: 0d3c03d1b667192f91223660a3163325cf83132662fe4d9f7d6e596bf7a995c2
- DejaVuSansMono.ttf: 54bf827eb99404e8f430c330ad30f063334f637eba0109b6a18d4f566a8e9dd8
- ProggyCleanConsole.fon: 48d7dab6b766151d3db5e29c8615289a1751f767802df0faf8e561b5a74897af

The committed BDF strikes (not the input fonts) are the build inputs.
Rerasterize with scripts/rasterize-alternate-fonts.py FONT_FOLDER; regenerate
the LVGL C source with scripts/generate-ink-fonts.py. All are 1 bpp.

## V3.8 size variants and weight
Compact and Large use separate hinted outline rasterizations for Open Sans,
Atkinson and DejaVu; the default Standard retains the previous normal roles.
For ProgCleanCo only, the original 7x13 Compact body remains native; new
Standard (10x18) and Large (12x22) body strikes are nearest-pixel
grid derivatives. Emphasis/title use a synthetic pixel emboldening:
expand right into runs of at least two white pixels, preserving a separating
white pixel and a right bearing. These are derivatives of the authentic
ProgCleanCo bitmap, not an upstream bold or outline font. See MIT notice.
Regenerate with rasterize-alternate-fonts.py using the same pinned font
inputs listed above plus OpenSans-Semibold.ttf and OpenSans-Bold.ttf.
All build-time bitmaps are 1 bpp; no runtime rasterizer or font downloads.
