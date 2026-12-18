#!/usr/bin/env python3
"""Send one local Bothy configuration transaction; never approves it remotely."""
import argparse,json,time
from pathlib import Path
import serial
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--port',required=True)
p.add_argument('--file',required=True,type=Path)
a=p.parse_args()
def unique(pairs):
 d={}
 for k,v in pairs:
  if k in d: raise ValueError(f'duplicate field: {k}')
  d[k]=v
 return d
data=json.loads(a.file.read_text(encoding='utf-8'),object_pairs_hook=unique)
if not isinstance(data,dict) or not 1<=len(data)<=32: p.error('expected 1–32 fields')
lines=['BOTHY-CONFIG/1']
for k,v in data.items():
 if not isinstance(k,str) or not k or '=' in k or not isinstance(v,(str,int,bool)): p.error('invalid field')
 if isinstance(v,bool): v=int(v)
 row=k+'='+str(v)
 if any(ord(c)<32 or ord(c)==127 for c in row) or len(row.encode())>320: p.error('invalid line')
 lines.append(row)
payload=('\n'.join(lines+['.',''])).encode()
if len(payload)>4096: p.error('transaction exceeds 4096 bytes')
with serial.Serial(a.port,115200,timeout=.25,write_timeout=3) as port:
 input('On unlocked Bothy: Settings > Device & controls > USB Configuration > Start > Yes. Press Enter here when it is listening. ')
 port.reset_input_buffer()
 port.write(payload);port.flush()
 until=time.monotonic()+120
 while time.monotonic()<until:
  line=port.readline().decode('ascii',errors='ignore').strip()
  if not line.startswith('BOTHY-CONFIG/1 '):continue
  print(line)
  if line.endswith('REVIEW'):print('Review all values and press Apply on Bothy, or Cancel.')
  if line.endswith(('APPLY-REQUESTED','INVALID','EXPIRED')):break
 else: print('No final response. Check the device; do not assume configuration was applied.')
