#!/usr/bin/env python3
"""Check all authored UI literal groups against the generated catalog.
Keep neutral identifiers and format strings distinct from translatable copy.
This check is lexical (not a whole-program dataflow proof); the host and UI
tests additionally exercise the real language switch, glyphs and persistence.
"""
import json,re,ast,subprocess,pathlib,sys
root=pathlib.Path(__file__).resolve().parents[1]
subprocess.run([sys.executable,str(root/'scripts/generate-localizations.py'),'--check'],check=True)
d=json.loads((root/'src/ui/i18n/catalog.json').read_text())
# LVGL 8.3.11 lv_symbol_def.h values used in translated compounds.
symbols={
    'LV_SYMBOL_BULLET': '•',
    'LV_SYMBOL_AUDIO': '\uf001',
    'LV_SYMBOL_VIDEO': '\uf008',
    'LV_SYMBOL_LIST': '\uf00b',
    'LV_SYMBOL_OK': '\uf00c',
    'LV_SYMBOL_CLOSE': '\uf00d',
    'LV_SYMBOL_POWER': '\uf011',
    'LV_SYMBOL_SETTINGS': '\uf013',
    'LV_SYMBOL_HOME': '\uf015',
    'LV_SYMBOL_DOWNLOAD': '\uf019',
    'LV_SYMBOL_DRIVE': '\uf01c',
    'LV_SYMBOL_REFRESH': '\uf021',
    'LV_SYMBOL_MUTE': '\uf026',
    'LV_SYMBOL_VOLUME_MID': '\uf027',
    'LV_SYMBOL_VOLUME_MAX': '\uf028',
    'LV_SYMBOL_IMAGE': '\uf03e',
    'LV_SYMBOL_TINT': '\uf043',
    'LV_SYMBOL_PREV': '\uf048',
    'LV_SYMBOL_PLAY': '\uf04b',
    'LV_SYMBOL_PAUSE': '\uf04c',
    'LV_SYMBOL_STOP': '\uf04d',
    'LV_SYMBOL_NEXT': '\uf051',
    'LV_SYMBOL_EJECT': '\uf052',
    'LV_SYMBOL_LEFT': '\uf053',
    'LV_SYMBOL_RIGHT': '\uf054',
    'LV_SYMBOL_PLUS': '\uf067',
    'LV_SYMBOL_MINUS': '\uf068',
    'LV_SYMBOL_EYE_OPEN': '\uf06e',
    'LV_SYMBOL_EYE_CLOSE': '\uf070',
    'LV_SYMBOL_WARNING': '\uf071',
    'LV_SYMBOL_SHUFFLE': '\uf074',
    'LV_SYMBOL_UP': '\uf077',
    'LV_SYMBOL_DOWN': '\uf078',
    'LV_SYMBOL_LOOP': '\uf079',
    'LV_SYMBOL_DIRECTORY': '\uf07b',
    'LV_SYMBOL_UPLOAD': '\uf093',
    'LV_SYMBOL_CALL': '\uf095',
    'LV_SYMBOL_CUT': '\uf0c4',
    'LV_SYMBOL_COPY': '\uf0c5',
    'LV_SYMBOL_SAVE': '\uf0c7',
    'LV_SYMBOL_BARS': '\uf0c9',
    'LV_SYMBOL_ENVELOPE': '\uf0e0',
    'LV_SYMBOL_CHARGE': '\uf0e7',
    'LV_SYMBOL_PASTE': '\uf0ea',
    'LV_SYMBOL_BELL': '\uf0f3',
    'LV_SYMBOL_KEYBOARD': '\uf11c',
    'LV_SYMBOL_GPS': '\uf124',
    'LV_SYMBOL_FILE': '\uf15b',
    'LV_SYMBOL_WIFI': '\uf1eb',
    'LV_SYMBOL_BATTERY_FULL': '\uf240',
    'LV_SYMBOL_BATTERY_3': '\uf241',
    'LV_SYMBOL_BATTERY_2': '\uf242',
    'LV_SYMBOL_BATTERY_1': '\uf243',
    'LV_SYMBOL_BATTERY_EMPTY': '\uf244',
    'LV_SYMBOL_USB': '\uf287',
    'LV_SYMBOL_BLUETOOTH': '\uf293',
    'LV_SYMBOL_TRASH': '\uf2ed',
    'LV_SYMBOL_EDIT': '\uf304',
    'LV_SYMBOL_BACKSPACE': '\uf55a',
    'LV_SYMBOL_SD_CARD': '\uf7c2',
    'LV_SYMBOL_NEW_LINE': '\uf8a2',
    'LV_SYMBOL_DUMMY': '\uf8ff',
}
token=re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\bLV_SYMBOL_\w+\b')
def literal(t):return t.startswith('"') or t in symbols
def value(t):
 if t in symbols:return symbols[t]
 s=ast.literal_eval(t)
 if '\\x' in t:
  try:return s.encode('latin1').decode('utf8')
  except (UnicodeDecodeError,UnicodeEncodeError):pass
 return s
# Stable codes, language-neutral technical abbreviations and diagnostic-only exceptions.
internal={'BOTHY_UI_AUDIT','[audit] page %d arg %lu: body %d px, overflow %d px\n',
          '[ui] unlocked\n','[ui] app %s\n','[ui] locked\n',
          'phone','contacts','sms','lxmf','rrc','settings','games','steps','mesh','messages','lora','btchat','%06lu',
          '0123456789abcdefABCDEF','0123456789abcdef',
          'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-',
          '%A %d %b','%a','%d %b','%s --','%s%s %d%%','ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789','%02u','ABCDEFG R#0123456789/','C4','E4','G4','200 ms',' ms','BT'}
internal.update({"device_name","lxmf_name","rrc_name","hub_host","hub_port","rrc_hub","wifi_ssid","SSID","wifi_password","ntp_server","espnow","ESP-NOW","USB","SIM","PIN","PUK"," KiB / "," KiB","250 ms","%u","%s","CDEF","GABR","CDEFGAB","PIN PUK USSD"})
internal.update({"RX ","  /  TX "," kb/s"," Hz"})
# App identifiers, formula tokens, protocol abbreviations and user file paths
internal.update({"alarm","library","calc","calendar","tasks","player","stream","notes","files","navigation","ssh","rss","stepgoal","BLE ","%.12g","DEG","RAD","AC","SCI","pi","ans","sin(","cos(","tan(","sqrt(","log(","ln(","exp(","abs(","%04d-%02d-%02d","/Voice","/Voice/voice-","/Voice/",".wav","SSH","RSS","https://","http://","/extracted-file",".copy",".pbm",".zip",".epub",".html",".xhtml",".txt",".md",".csv",".log",".bounds","%lf %lf %lf %lf","%.5f, %.5f"})
files=list((root/'src/ui').glob('*.cpp'))+list((root/'src/ui/apps').glob('*.cpp'))
extra=[root/'src/boards/tdeckmax/app/FirmwareBackend.cpp',root/'src/boards/tdeckmax/main.cpp',root/'src/boards/tdeckmax/app/RrcConsole.cpp',root/'src/motion/MotionPolicy.h']
unclassified=[];missing=[];count=0
for p in files+extra:
 s=p.read_text();ms=list(token.finditer(s));i=0
 while i<len(ms):
  m=ms[i]
  if not literal(m.group()):i+=1;continue
  j=i+1
  while j<len(ms) and literal(ms[j].group()) and not s[ms[j-1].end():ms[j].start()].strip():j+=1
  k=''.join(value(t.group()) for t in ms[i:j])
  before=s[max(0,m.start()-20):m.start()]
  wrapped=bool(re.search(r'\bTR\(\s*$',before))
  line=s.count('\n',0,m.start())+1
  if wrapped:
   count+=1
   if k not in d:missing.append((str(p.relative_to(root)),line,k))
  elif p in files and re.search(r'[A-Za-z]',k) and len(k.strip())>1:
   if not (k in d or k in internal or re.fullmatch(r'[\w/.-]+\.(?:h|hpp)',k)):
    unclassified.append((str(p.relative_to(root)),line,k))
  i=j
for p,n,k in missing+unclassified:print(f'{p}:{n}: {k!r}')
if missing or unclassified:raise SystemExit(f'{len(missing)} missing TR keys, {len(unclassified)} unclassified literals')
print(f'PASS: {count} literal translation call sites; UI literals classified')
