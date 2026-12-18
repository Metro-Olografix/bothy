'use strict';
// Monochrome transport. No raster sampling, interpolation or thresholding.
const fs=require('node:fs'),path=require('node:path'),zlib=require('node:zlib');
const put=(name,data)=>{fs.mkdirSync(path.dirname(name),{recursive:true});fs.writeFileSync(name,data)};
const canvas=(w,h)=>Array.from({length:h},()=>Array(w).fill(0));
function pack(rows,invert=false){const w=rows[0].length,h=rows.length,stride=(w+7)>>3;
 const b=Buffer.alloc(stride*h);
 rows.forEach((row,y)=>row.forEach((v,x)=>{if((v===1)!==invert)b[stride*y+(x>>3)]|=128>>(x%8)}));return b;}
function pbm(p){return Buffer.concat([Buffer.from('P4\n'+p[0].length+' '+p.length+'\n'),pack(p)])}
function integer(v){let bytes=Buffer.alloc(4);bytes.writeUInt32BE(v);return bytes}
function crc32(data){let crc=-1;for(let byte of data){crc^=byte;for(let i=0;i<8;i++)crc=(crc>>>1)^((crc&1)?0xedb88320:0)}return (crc^-1)>>>0}
function chunk(type,payload){let buf=Buffer.concat([Buffer.from(type),payload]);return Buffer.concat([integer(payload.length),buf,integer(crc32(buf))])}
function png(p){
 let w=p[0].length,h=p.length,stride=(w+7)>>3,raw=pack(p,true);
 let scan=Buffer.alloc((stride+1)*h);for(let y=0;y<h;y++)raw.copy(scan,y*(stride+1)+1,y*stride,(y+1)*stride);
 let hdr=Buffer.concat([integer(w),integer(h),Buffer.from([1,0,0,0,0])]);
 return Buffer.concat([Buffer.from('89504e470d0a1a0a','hex'),chunk('IHDR',hdr),chunk('IDAT',zlib.deflateSync(scan,{level:9})),chunk('IEND',Buffer.alloc(0))])
}
function draw(p,x,y,w,h,t=1){
 if(!(Number.isInteger(x)&&Number.isInteger(y)&&x>=0&&y>=0&&x+w<=p[0].length&&y+h<=p.length))throw Error([x,y,w,h,p[0].length,p.length]);
 for(let j=0;j<h;j++)p[y+j].fill(t,x,x+w);
}
function paste(p,g,x,y,s=1,inverted=false){
 if(inverted)draw(p,x,y,g[0].length*s,g.length*s);
 g.forEach((row,j)=>row.forEach((v,i)=>{if(v)draw(p,x+i*s,y+j*s,s,s,Number(!inverted))}));
}
module.exports={put,canvas,pack,pbm,png,draw,paste};
