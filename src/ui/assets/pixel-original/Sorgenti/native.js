'use strict';
// Run 'node native.js <path/to/pixel-ink.json>' to export the LVGL font input.
const fs=require('node:fs'),path=require('node:path');
const {slugs,icons}=require('./apps.js');
const {status,quick}=require('./micro.js');
function convert(group){
  let pairs=Object.entries(group).map(([cp,p])=>[Number(cp).toString(16),p.map(r=>r.join(''))]);
  return Object.fromEntries(pairs.sort(([a],[b])=>a.localeCompare(b)));
}
const groups={icons:convert(Object.fromEntries(slugs.map((id,i)=>[0xe100+i,icons[id]]))),radio_icons:convert(quick),status_icons:convert(status)};
if(require.main===module){
  const filename=process.argv[2]||'pixel-ink.json';
  fs.mkdirSync(path.dirname(filename),{recursive:true});fs.writeFileSync(filename,JSON.stringify(groups,null,2)+'\n');
}
module.exports=groups;
