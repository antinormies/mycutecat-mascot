// Reduces a dense static GLB, keeping the face box (config "faceBox") finer than the rest.
//   MESHOPT=/path/to/node_modules/meshoptimizer/index.js node simplify.mjs in.glb config.json outdir
import fs from 'fs';
const {MeshoptSimplifier: M} = await import(process.env.MESHOPT || 'meshoptimizer');
await M.ready;
const [,, src, cfgPath, out] = process.argv; const cfg=JSON.parse(fs.readFileSync(cfgPath));
const [x0,x1,y0,y1,z0]=cfg.faceBox, ft=cfg.faceTriangles, bt=cfg.bodyTriangles; const b=fs.readFileSync(src);
const n=b.readUInt32LE(12), j=JSON.parse(b.subarray(20,20+n)), off=28+n;
const get=(i,c,T)=>{const a=j.accessors[i],v=j.bufferViews[a.bufferView];const o=off+(v.byteOffset||0)+(a.byteOffset||0);const s=v.byteStride||c*T.BYTES_PER_ELEMENT;
 if(s!==c*T.BYTES_PER_ELEMENT) throw 'stride'; return new T(b.buffer.slice(b.byteOffset+o,b.byteOffset+o+a.count*s));};
const p=j.meshes[0].primitives[0];
const P=get(p.attributes.POSITION,3,Float32Array),N=get(p.attributes.NORMAL,3,Float32Array),U=get(p.attributes.TEXCOORD_0,2,Float32Array);
const I=new Uint32Array(get(p.indices,1,j.accessors[p.indices].componentType===5125?Uint32Array:Uint16Array));
const nv=P.length/3, A=new Float32Array(nv*5); for(let i=0;i<nv;i++){A.set(N.subarray(i*3,i*3+3),i*5);A.set(U.subarray(i*2,i*2+2),i*5+3);}
const F=[],R=[]; for(let t=0;t<I.length;t+=3){let c=[0,0,0];for(let k=0;k<3;k++)for(let d=0;d<3;d++)c[d]+=P[I[t+k]*3+d]/3;
 (c[0]>+x0&&c[0]<+x1&&c[1]>+y0&&c[1]<+y1&&c[2]>+z0?F:R).push(I[t],I[t+1],I[t+2]);}
const go=(ix,target)=>{const [r,e]=M.simplifyWithAttributes(new Uint32Array(ix),P,3,A,5,[.3,.3,.3,1.0,1.0],null,target*3,0.05,['LockBorder']);console.log(ix.length/3,'->',r.length/3,'err',e);return r;};
const f=go(F,+ft), r=go(R,+bt); fs.mkdirSync(out,{recursive:true});
fs.writeFileSync(out+'/idx.bin',Buffer.from(Uint32Array.from([...f,...r]).buffer)); fs.writeFileSync(out+'/nface.txt',String(f.length));
fs.writeFileSync(out+'/P.bin',Buffer.from(P.buffer));fs.writeFileSync(out+'/N.bin',Buffer.from(N.buffer));fs.writeFileSync(out+'/U.bin',Buffer.from(U.buffer));
