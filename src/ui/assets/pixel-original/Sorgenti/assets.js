'use strict';
const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto');
const {put,canvas,pack,pbm,png,draw,paste}=require('./bitmap.js');
const {slugs,names,icons,display}=require('./apps.js');
const {status,quick,bonus}=require('./micro.js');
const ids=['lte','lte_off','wifi','wifi_off','lora','lora_off','gnss','gnss_off','bluetooth','bluetooth_off','sd','sd_off','audio','audio_off'];
const labels=['LTE','LTE spento','Wi-Fi','Wi-Fi spento','LoRa','LoRa spenta','GNSS','GNSS spento','Bluetooth','Bluetooth spento','microSD','microSD assente','Audio','Silenzioso'];
let extras=['Batteria scarica','Batteria 1/4','Batteria 2/4','Batteria 3/4','Batteria piena','Ricarica','Suoneria','Suoneria spenta','Chiamata','In entrata','In uscita','Persa','Wi-Fi debole','Wi-Fi medio','Bloccato','Sbloccato','Accensione','Microfono','Microfono spento','Riproduci','Pausa','Stop'];
let entries=[];
function item(family,id,cp,label,p){
 if(![16,32,48].includes(p.length)||!p.every(row=>row.length===p.length&&row.every(v=>v===0||v===1)))throw Error(id);
 const codepoint=cp?'U+'+cp.toString(16).toUpperCase():'';
 const prefix={app:'app',quick:'quick',status:'status',extra:'extra'}[family]+'_'+p.length;
 const base=prefix+'/'+id;
 entries.push({family,base,id,codepoint,label,size:p.length,p});
}
slugs.forEach((id,i)=>item('app',id,0xe100+i,names[i],icons[id]));
for(let [f,m] of [['quick',quick],['status',status]])for(let [cp,p] of Object.entries(m)){
 cp=Number(cp);
 const id=ids[cp-0xe120]||(cp===0xe140?'lte_unavailable':'lte_'+(cp-0xe130));
 const label=labels[cp-0xe120]||(cp===0xe140?'LTE non disponibile':'LTE '+(cp-0xe130)+'/4');
 item(f,id,cp,label,p);
}
Object.entries(bonus).forEach(([id,p],i)=>item('extra',id,null,extras[i],p));
if(require.main===module){
 let dir=process.argv[2]||'Bitmap';
 let header=['#ifndef BOTHY_PIXEL_INK_H','#define BOTHY_PIXEL_INK_H','#include <stdint.h>','/* Packed 1 bpp. 1 = foreground. Leftmost bit is the MSB. Each row byte aligned. */',''];
 let csv=['gruppo,id,etichetta,glifo,lato_px,byte,percorso_png,percorso_pbm'];
 for(let {base,family,id,label,size,codepoint,p} of entries){
  put(path.join(dir,base+'.png'),png(p));put(path.join(dir,base+'.pbm'),pbm(p));
  const b=pack(p),decl='bothy_'+family+'_'+id;
  csv.push([family,id,label,codepoint,size,b.length,base+'.png',base+'.pbm'].join(','));
  header.push('/* '+label+' '+codepoint+' | '+size+' x '+size+' */','static const uint8_t '+decl+'['+b.length+'] = {');
  for(let i=0;i<b.length;i+=12)header.push('    '+Array.from(b.subarray(i,i+12),n=>'0x'+n.toString(16).padStart(2,'0')).join(', ')+',');
  header.push('};','');
 }
 put(path.join(dir,'bothy_pixel_ink.h'),header.concat('#endif','').join('\n'));
 put(path.join(dir,'indice.csv'),csv.join('\n')+'\n');
 console.log('Bitmaps:',entries.length);
}
module.exports={entries,ids,labels,extras};
