#!/usr/bin/env python3
"""Losslessly pack the pinned Bosch image, without modifying its code."""
import pathlib,re,zlib,hashlib
root=pathlib.Path(__file__).resolve().parents[1]
src=root/'src/boards/tdeckpro/hal/bosch/BHI260AP.fw.h'
dst=src.with_name('BHI260AP.packed.h')
original=src.read_bytes()
assert hashlib.sha256(original).hexdigest()=='d72c44cef2fade4050a5b12a8649f6e38ab9008253ed5ad90f25066b099cee29','Unexpected Bosch dependency'
raw=bytes(int(v,16) for v in re.findall(rb'0x([0-9a-fA-F]{2})\b',original))
packed=zlib.compress(raw,9)
assert zlib.decompress(packed)==raw
dst.write_text('// Generated from pinned Bosch firmware by scripts/pack-bhi260ap.py.\n'+f'static constexpr size_t bhiRawSize={len(raw)};\nstatic const uint8_t bhiPacked[]={{\n'+',\n'.join(','.join(map(str,packed[i:i+24])) for i in range(0,len(packed),24))+'\n};\n')
print(f'Bosch firmware: {len(raw)} -> {len(packed)} bytes; SHA256 {hashlib.sha256(raw).hexdigest()}')
