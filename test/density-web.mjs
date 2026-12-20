// Exercise the single-file delivery path with no GL or network dependency.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const html=readFileSync('build/density-web/arch.html','utf8');
const [,payload]=html.match(/atob\('([A-Za-z0-9+/=]+)'\)/);
const {instance:{exports:m}}=await WebAssembly.instantiate(Buffer.from(payload,'base64'));
m._initialize();
const n=m.generate();
assert(n>40000 && n<50000);
const data=new Float32Array(m.memory.buffer,m.records(),8*n);
let sky=0,ceiling=0,floor=0;
for(let i=0;i<data.length;i+=8){
  const [x,y,z,r,nx,ny,nz,v]=data.subarray(i,i+8);
  assert(Math.max(Math.abs(x),Math.abs(y),Math.abs(z))<16);
  assert(r>0 && r<.55 && Math.abs(Math.hypot(nx,ny,nz)-1)<.0001);
  assert(v>=0 && v<=1);
  if(Math.abs(x)<1 && Math.abs(z)<1){
    if(y>7 && ny>0) sky++;
    if(y>3 && ny<0) ceiling++;
    if(Math.abs(y)<1 && ny>0) floor++;
  }
}
assert(sky && ceiling && floor);
const saved=data.slice();
assert.equal(m.generate(),n);
assert.deepEqual(data,saved);
console.log(n,'repeatable surface elements including the arch ceiling and floor');
