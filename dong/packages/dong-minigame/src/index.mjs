// SPDX-License-Identifier: MIT
export const DONG_WEB_ABI_VERSION=1,DONG_DRAWLIST_ABI_VERSION=1,TSFG_CAPABILITY_DENIED=-100;
const TS="fuel,depth,divide-zero,bounds,borrow-conflict,span-expired,span-readonly,span-escape,undefined-numeric,tdz,narrow,oom,invalid-handle,remainder-zero,shift-count,invalid-utf8".split(","),tn=c=>!c?"none":c===12?"r05-execution-abort-oom":c>0&&c<17?`r01-t-${TS[c-1]}`:"unknown-trap",u=x=>x>>>0,M=Math,X=M.max,N=M.min,C=M.ceil,R=M.round,S=String,BI=BigInt,U8=Uint8Array,F3=Float32Array,M0=Map,P=Promise,N6=1000000n,wN=()=>BI(Date.now())*N6,IP="InvalidStaticWasmPath",CD="CapabilityDenied",SF="sans-serif",L=[1,160,0,4,20,36,40,44,48,52,56,72,76,80,84,88,92,144,148,152,20,20,28,32];
export class WebCapabilityError extends Error{constructor(r,m,c=-100){super(m||r);this.name="WebCapabilityError";this.reason=r;this.code=c;}}
const deny=(r,m,c=-100)=>{throw new WebCapabilityError(r,m,c);};
export function validateStaticWasmPath(p0){
typeof p0!="string"&&deny(IP);
const p=p0.trim();
(!p||/[\0\\\r\n\t?#]|\.\.|%2e|%2f|%5c|^(?:[a-z][a-z0-9+.-]*:|\/\/)/i.test(p)||!/[^/]\.wasm(?:\.br)?$/i.test(p))&&deny(IP,p0);
return p;
}
export function detectMinigamePlatform(e=globalThis,p="auto"){
p!=="auto"&&p!=="wechat"&&p!=="douyin"&&deny("InvalidMinigamePlatform",p);
const h=e||globalThis,w=p!="douyin"&&h.WXWebAssembly?.instantiate?.call,d=!w&&p!="wechat"&&h.TTWebAssembly?.instantiate?.call;
!w&&!d&&deny("MinigameRuntimeUnavailable");
return{platform:w?"wechat":"douyin",wasmApi:w?h.WXWebAssembly:h.TTWebAssembly,runtimeApi:(w?h.wx:h.tt)||null};
}
function mkC(e){
const g=(k,d)=>e&&k in e?e[k]:d,TE=g("TextEncoder",typeof TextEncoder<"u"&&TextEncoder),TD=g("TextDecoder",typeof TextDecoder<"u"&&TextDecoder),te=TE?.call&&new TE,td=TD?.call&&new TD("utf-8"),fc=S.fromCharCode;
return{
enc:s=>{if(te)return te.encode(s);const o=[];for(let i=0,c,l;i<s.length;i++){c=s.charCodeAt(i);if(c>>10===54)c=(l=s.charCodeAt(i+1))>>10===55?(i++,65536+(c-55296<<10)+l-56320):65533;else if(c>>10===55)c=65533;c<128?o.push(c):c<2048?o.push(192|c>>6,128|c&63):c<65536?o.push(224|c>>12,128|c>>6&63,128|c&63):o.push(240|c>>18,128|c>>12&63,128|c>>6&63,128|c&63);}return new U8(o);},
dec:b=>{if(!b.length)return"";if(td)return td.decode(b);let r="",i=0;const ch=[],k=x=>x>>6===2,q=()=>b[i++]&63,f=()=>{r+=fc.apply(null,ch);ch.length=0;};while(i<b.length){const x=b[i++],a=b[i],c=b[i+1],d=b[i+2];if(x<128)ch.push(x);else if(x>193&&x<224&&k(a))ch.push((x&31)<<6|q());else if(x>223&&x<240&&k(a)&&k(c)&&!(x===224&&a<160)&&!(x===237&&a>159))ch.push((x&15)<<12|q()<<6|q());else if(x>239&&x<245&&k(a)&&k(c)&&k(d)&&!(x===240&&a<144)&&!(x===244&&a>143)){const o=((x&7)<<18|q()<<12|q()<<6|q())-65536;ch.push(55296+(o>>10),56320+(o&1023));}else ch.push(65533);ch.length>4095&&f();}return ch.length&&f(),r;},
};
}
const toU8=(d,e)=>typeof d=="string"?e(d):d instanceof U8?d:ArrayBuffer.isView(d)?new U8(d.buffer,d.byteOffset,d.byteLength):new U8(d),u64=v=>BI.asUintN(64,v),smStep=(s,d)=>{for(let i=0,z;i<d.length;i++)z=u64(((s=u64(s+0x9e3779b97f4a7c15n))^s>>30n)*0xbf58476d1ce4e5b9n),z=u64((z^z>>27n)*0x94d049bb133111ebn),d[i]=Number((z^z>>31n)&255n);return s;},scNs=(d,ms)=>{const c=d>0?d:0,w=M.trunc(c);return BI(w)*(ms?N6:1000n)+BI(M.trunc((c-w)*(ms?1e6:1e3)));},nP=p=>S(p||"").trim().replace(/\\+/g,"/").replace(/^[./]+/,"");
export function createMinigameHostImports(o={}){
const env=o.env||globalThis,rt=o.runtimeApi||env.wx||env.tt,{enc,dec}=mkC(env),vf=new M0,L0=[],P0=new Set,tM=new M0,bM=new M0,fS=new Set,fs0={probeHits:0,tofuMisses:0,fsCacheHits:0,cdnRequests:0,fontsRegistered:0};
let mem=0,buf=0,m8,m3,mf,md,gc=0,lt=null,ts=0,fb=null,ex=0,eng=0,c2=0,x2=0,rs=o.entropySeed!=null?u64(BI(o.entropySeed)):null;
const sy=()=>{if(mem.buffer!==buf)buf=mem.buffer,m8=new U8(buf),m3=new Uint32Array(buf),mf=new F3(buf),md=new DataView(buf);},u8=()=>(sy(),m8),u32=()=>(sy(),m3),f32=()=>(sy(),mf),dv=()=>(sy(),md),z2=(a,b)=>(u32()[u(a)>>2]=u32()[u(b)>>2]=0),nop=()=>0,s64=(p,v)=>dv().setBigUint64(u(p),v,1),f0=f=>f<3?0:8,dw=k=>ex?.["dong_web_"+k];
const rS=(p,n)=>u(n)?dec(u8().subarray(p=u(p),p+u(n))):"",rF=(p,n)=>rS(p,n)||SF,rC=p=>{const a=u(p);if(!a)return"";const m=u8();let i=a;while(m[i]&&i-a<512)i++;return dec(m.subarray(a,i));};
const al0=n=>{const p=u(dw("alloc")(X(1,n)));if(!p)throw Error("OOM");return p;},fr=p=>p&&dw("free")?.(p),al=(n,f)=>{const p=al0(n);try{return f(p);}finally{fr(p);}},wB=(d,f)=>{const s=toU8(d,enc);return al(s.length,p=>(s.length&&u8().set(s,p),f(p,s.length)));},wS=(s,f)=>wB(enc(S(s)),f),wZ=(n,f)=>al(n,p=>(n&&u8().fill(0,p,p+n),f(p))),trk=p=>(P0.add(p),p.finally(()=>P0.delete(p))),gFs=()=>rt?.getFileSystemManager?.(),req=(url,ok,fail)=>rt.request({url,responseType:"arraybuffer",success:ok,fail});
let now=wN;
if(o.monotonicNowNs)now=()=>BI(o.monotonicNowNs());
else if(o.deterministicClock){const d=o.deterministicClock;let c=BI(d.startNs??0n),s=BI(d.stepNs??1000n);now=()=>(c+=s)-s;}
else{const pf=rt?.getPerformance?.();if(pf?.now){let ms=o.platform=="douyin"||rt===env.tt&&!env.wx;if(!ms)try{ms=/devtools/i.test((rt.getDeviceInfo||rt.getSystemInfoSync)?.()?.platform);}catch{}const t0=pf.now();now=()=>scNs(pf.now()-t0,ms);}else if(env.performance?.now)now=()=>scNs(env.performance.now(),1);}
const fR=dst=>{if(rs!==null)return void(rs=smStep(rs,dst));if(env.crypto?.getRandomValues){for(let k=0,l=dst.length;k<l;k+=65536)env.crypto.getRandomValues(dst.subarray(k,N(l,k+65536)));return;}const tk=now();fb=smStep(fb===null?u64(tk^0x243f6a8885a308d3n):u64(fb^tk*0x9e3779b97f4a7c15n),dst);};
for(const[k,v]of Object.entries(o.files||{}))vf.set(nP(k),toU8(v,enc));
const g2d=(w=64,h=64)=>{!c2&&rt?.createCanvas&&(c2=rt.createCanvas(),x2=c2?.getContext?.("2d")||0);c2&&x2&&(c2.width<w&&(c2.width=w),c2.height<h&&(c2.height=h));return x2;},cf=(f,w,it,s)=>`${it?"italic ":""}${w||400} ${s}px ${(f||SF).trim()||SF}`,dr2=(cx,fn,ch,x,y,w,h)=>(cx.clearRect(0,0,w,h),cx.font=fn,cx.fillStyle="#fff",cx.textBaseline="alphabetic",cx.fillText(ch,x,y),cx.getImageData(0,0,w,h).data);
const rf=(f,b,w=400,it=0)=>{const fn=dw("register_memory_font");if(!fn||!eng||!b?.length)return -1;const rc=wS(f,(p,n)=>wB(b,(q,m)=>fn(p,n,w|0,it|0,q,m)|0));rc||(fs0.fontsRegistered++,ex.dong_engine_invalidate_commands?.(eng),o.onNeedsRender?.());return rc;};
const lCdn=(f,s)=>{const c=o.cdnFallbackFontUrl,u0=s&&/^https?:/i.test(s)?s:c?.call?c(f,s):c;if(!u0||fS.has(u0))return;fS.add(u0);let h=0;for(let i=0;i<u0.length;i++)h=(h*31+u0.charCodeAt(i))|0;const fs=gFs(),dp=rt?.env?.USER_DATA_PATH,dir=dp&&dp+"/dong_fonts",fp=dir&&`${dir}/${u(h).toString(16)}.ttf`;try{const d=fs&&fp&&fs.readFileSync(fp);if(d)return fs0.fsCacheHits++,rf(f,toU8(d,enc));}catch{}rt?.request&&(fs0.cdnRequests++,trk(new P(r=>req(u0,v=>{const b=v?.data&&toU8(v.data,enc);if(b?.length){try{fs&&fp&&(fs.mkdirSync?.(dir,1),fs.writeFileSync(fp,b.buffer));}catch{}rf(f,b);}r();},r))));};
const rLoc=p=>{const k=nP(p);if(vf.has(k))return vf.get(k);try{const d=gFs()?.readFileSync?.(p);if(d)return toU8(d,enc);}catch{}return null;},dNet=(id,st,bd)=>{const fn=dw("complete_fetch"),b=bd&&toU8(bd,enc);fn&&eng&&(b?.length?wB(b,(p,n)=>fn(eng,u(id),st,p,n)):fn(eng,u(id),st,0,0));},lg=(l,p,n)=>{const m=rS(p,n),t=now();L0.length>=(o.maxLogEntries||1024)&&L0.shift();L0.push({level:l|0,message:m,timestampNs:t});o.onLog?.(l|0,m,t);};
const imports={
wasi_snapshot_preview1:{clock_time_get:(i,_p,r)=>(s64(r,i?now():wN()),0),fd_write:(f,iv,n,nw)=>{if(f<1||f>2)return 8;const w=u32(),m=u8();let t=0,s="";for(let i=u(n),j=u(iv)>>2;i--;){const p=w[j++],l=w[j++];l&&(s+=dec(m.subarray(p,p+l)),t+=l);}w[u(nw)>>2]=t;s&&o.onLog?.(f>1?3:1,s,now());return 0;},fd_seek:(f,_o,_w,r)=>(s64(r,0n),f<3?29:8),fd_close:f0,fd_read:(f,_i,_l,r)=>(u32()[u(r)>>2]=0,f0(f)),fd_fdstat_get:(f,s)=>f0(f)||(s=u(s),u8().fill(0,s,s+24)[s]=2,0),environ_sizes_get:z2,environ_get:nop,args_sizes_get:z2,args_get:nop,proc_exit:c=>{throw Error(c);},random_get:(p,n)=>(u(n)&&fR(u8().subarray(p=u(p),p+u(n))),0)},
tsfg_host:{monotonic_now_ns:()=>now(),fill_entropy(p,n){p=u(p);n=u(n);if(!n)return 0;let m=u8();if(p+n>m.length)return -1;if(!o.fillEntropy)return fR(m.subarray(p,p+n)),0;const t=new U8(n),r=o.fillEntropy(t)|0;return r||(m=u8(),p+n>m.length?-1:(m.set(t,p),0));},on_memory_grow(a,b){gc++;buf=0;mem&&sy();o.onMemoryGrow?.(u(a),u(b));},log_write:lg,on_trap(c,p,n){ts++;o.onTrap?.(lt={trapCode:c,trapName:tn(c),message:rS(p,n),timestampNs:now()});}},
dong_host:{log:lg,fs_exists:(p,n)=>+!!rLoc(rS(p,n)),fs_read_all(p,n,a,c){const b=rLoc(rS(p,n));if(!b)return z2(a,c),1;const l=b.length,d=l?al0(l):0;l&&u8().set(b,d);u32()[u(a)>>2]=d;u32()[u(c)>>2]=l;return 0;},fetch_async(_v,i,p,n){const q=rS(p,n),l=rLoc(q);trk(l||!rt?.request?P.resolve().then(()=>dNet(i,l?200:0,l)):new P(r=>req(q,v=>(dNet(i,v?.statusCode??200,v?.data),r()),()=>(dNet(i,0,0),r()))));return 0;},host_event:(a,b,c,d)=>o.onHostEvent?.(rS(a,b),rS(c,d)),can_handle_codepoint(cp,fp,fn){const c=u(cp),f=rF(fp,fn),cx=g2d();if(!cx?.getImageData)return lCdn(f),0;if(c<33||c===160||c===12288)return 1;const bk=f+"|"+(c>>>8);if(bM.has(bk))return fs0.probeHits++,bM.get(bk);if(c>1114111)return 0;const f1=cf(f,400,0,10),g1=x=>dr2(cx,f1,x,1,10,12,12),tf=tM.get(f)||tM.set(f,g1("\uffff")).get(f),gs=g1(S.fromCodePoint(c)),nz=a=>a.some(v=>v),ok=+(nz(gs)&&!(nz(tf)&&gs.every((v,i)=>v===tf[i])));bM.set(bk,ok);ok||(fs0.tofuMisses++,lCdn(f));return ok;},text_measure(tp,n,fp,fn,w,i,sz,o0){const cx=g2d();if(!cx?.measureText)return 0;const s=X(1,sz||16),B="actualBoundingBox";cx.font=cf(rS(fp,fn),w,i,s);const m=cx.measureText(rS(tp,n)),a=m[B+"Ascent"]||s*.8,d=m[B+"Descent"]||s*.2;f32().set([m.width||0,a,d,X(s*1.2,a+d)],u(o0)>>2);return 1;},request_font_load(a,b,c,d){const f=rF(a,b),s=rS(c,d),l=s&&rLoc(s);l?rf(f,l):lCdn(f,s);}},
};
const rh=(sp,cp,px,d)=>{const cx=g2d(),c=u(cp);if(!cx?.getImageData||c>1114111)return 0;const[f,wt,it]=sp.slice(7).split(":"),ch=S.fromCodePoint(c),sc=R(px*d)||1,pd=C(2*d),fn=cf(f,+wt,+it,sc);cx.font=fn;const w=C((cx.measureText(ch).width||sc)+pd+pd)||1,as=C(sc*.88),h=C(sc*1.25+pd+pd)||1,g0=dr2(g2d(w,h),fn,ch,pd,as+pd,w,h);return[w,h,-pd,as+pd,new U8(g0.buffer,g0.byteOffset,g0.byteLength)];};
return{imports,enc,dec,logs:L0,fontStats:fs0,attachMemory:m=>(mem=m,buf=0,sy()),mountFile:(p,d)=>vf.set(nP(p),toU8(d,enc)),clearLastTrap:()=>(lt=null),flushPending:()=>P.allSettled(P0).then(nop),get lastTrap(){return lt;},get growCount(){return gc;},_:[u8,u32,f32,dv,rC,wB,wS,wZ,rh,rf,al0,fr,dw,()=>ts,(e,p)=>{ex=e;eng=u(p);}]};
}
const H0="#version 300 es\nprecision highp float;",VS=H0+"layout(location=0)in vec2 a;layout(location=1)in vec4 r,c,u,p;uniform vec2 vp;out vec2 l,t,s;out vec4 vc,vv;void main(){gl_Position=vec4((r.xy+a*r.zw)/max(vp,1.)*vec2(2,-2)+vec2(-1,1),0,1);l=a;t=mix(u.xy,u.zw,a);s=r.zw;vc=c;vv=p;}",FS=H0+"uniform sampler2D tx;uniform int sc;uniform float sp[16];uniform vec4 cl[16];in vec2 l,t,s;in vec4 vc,vv;out vec4 o;float sd(vec2 p,vec2 h,float r){r=clamp(r,0.,min(h.x,h.y));vec2 q=abs(p)-h+r;return length(max(q,0.))+min(max(q.x,q.y),0.)-r;}float aa(float d){return clamp(.5-d/max(fwidth(d),.75),0.,1.);}void main(){float m=vv.x;vec2 h=max(s*.5,1e-3),p=l*s-h;o=vc;if(m>.5){if(m<1.5){float d=sd(p,h,vv.y);o.a*=vv.z>0.?aa(d)-aa(d+vv.z):aa(d);}else if(m<2.5){float g=max(vv.z*.6,.5);o.a*=1.-smoothstep(-g,g+g,sd(p,max(h-vv.w,1e-3),vv.y));}else if(m<5.5){vec4 q=texture(tx,t);o=m<3.5?q*vc:vec4(m<4.5?vc.rgb:q.rgb,vc.a*q.a);}else{float a=vv.z,c=cos(a),sn=sin(a),hp=abs(sn)*h.x+abs(c)*h.y,x=m<7.5?clamp((p.x*sn-p.y*c+hp)/max(1e-4,hp+hp),0.,1.):fract((atan(p.y,p.x)-a+1.5708)/6.2832);if(sc>0){o=cl[0];for(int i=1;i<16&&i<sc;i++)o=mix(o,cl[i],clamp((x-sp[i-1])/max(1e-5,sp[i]-sp[i-1]),0.,1.));}if(vv.y>.25)o.a*=aa(sd(p,h,vv.y));}}}";
function mkGl(g,rt,H,onHV){
const[u8,u32,f32,,rC,,,wZ,rh,,al0,fr,dw]=H._,A=2048,T=3553,B=34962,R0=6408,pr=g.createProgram(),sh=(k,s)=>{const x=g.createShader(k);g.shaderSource(x,s);g.compileShader(x);g.attachShader(pr,x);g.deleteShader(x);},in0=new F3(32768),sP=new F3(16),sC=new F3(64),qv=g.createBuffer(),iv=g.createBuffer(),vao=g.createVertexArray(),bt0=t=>g.bindTexture(T,t),mkT=(w,h,px)=>{const t=g.createTexture();bt0(t);for(let k=10240;k<10244;k++)g.texParameteri(T,k,k<10242?9729:33071);w?g.texImage2D(T,0,R0,w,h,0,R0,5121,px):g.texImage2D(T,0,R0,R0,5121,px);return t;};
sh(35633,VS);sh(35632,FS);g.linkProgram(pr);g.bindBuffer(B,qv);g.bufferData(B,new F3([0,0,1,0,0,1,1,1]),35044);g.bindBuffer(B,iv);g.bufferData(B,in0.byteLength,35048);
g.bindVertexArray(vao);for(let i=0;i<5;i++){g.bindBuffer(B,i?iv:qv);g.enableVertexAttribArray(i);g.vertexAttribPointer(i,i?4:2,5126,0,i?64:0,i?(i-1)*16:0);g.vertexAttribDivisor(i,i?1:0);}g.pixelStorei(3317,1);
const wh=mkT(1,1,new U8(4).fill(255)),at=mkT(A,A,null),[uVp,uSc,uSp,uCl]="vp,sc,sp,cl".split(",").map(k=>g.getUniformLocation(pr,k)),fP=new M0,gp=new M0,img=new M0,st={commandCount:0,drawCalls:0,instancedQuads:0,gradientDraws:0,textGlyphs:0,layerCount:0};
let ax=1,ay=1,ah=0,cn=0,bt=0,dp=1,rB=0,rC0=1<<15,rI=0,tI=0,dn=0,dg=0;
const fl=()=>{if(!cn)return;bt0(bt||wh);g.bufferSubData(B,0,in0.subarray(0,cn*16));g.drawArraysInstanced(5,0,4,cn);st.drawCalls++;cn=0;},ps=(tx,...a)=>{if(a[2]<=0||a[3]<=0)return;const t=tx||wh;cn&&(bt!==t||cn>2047)&&fl();bt=t;in0.set(a,cn++*16);st.instancedQuads++;},q=(x,y,w,h,r,b0,b,a,m=0,c=0,d=0,e=0)=>ps(0,x,y,w,h,r,b0,b,a,0,0,1,1,m,c,d,e),upG=b=>{const[w,h]=b;if(ax+w>2047)ax=1,ay+=ah+1,ah=0;if(ay+h>2047)fl(),ax=ay=1,ah=0,gp.clear();const x=ax,y=ay;ax+=w+1;ah=X(ah,h);bt0(at);g.texSubImage2D(T,0,x,y,w,h,R0,5121,b[4]);return[x/A,y/A,(x+w)/A,(y+h)/A,w/dp,h/dp,b[2]/dp,b[3]/dp,b[5]?5:4];},rst=()=>{dg++;fP.clear();gp.clear();ax=ay=1;ah=0;for(const t of img.values())t&&g.deleteTexture(t);img.clear();};
return{stats:st,resetDocumentCaches:rst,render(ex,eng,w,h,d=1){
const E=k=>ex["dong_engine_"+k],vw=X(1,w),vh=X(1,h),pw=R(vw*(d=dp=X(1,d))),ph=R(vh*d);for(const k in st)st[k]=0;
const nf=wZ(4,cp=>[u(ex.dong_drawlist_get_commands(eng,cp)),u32()[cp>>2]]),cl=[],lo=[],sc=r=>r?(g.enable(3089),g.scissor(X(0,r[0]*d|0),X(0,ph-(r[1]+r[3])*d|0),C(r[2]*d),C(r[3]*d))):g.disable(3089);
st.commandCount=nf[1];g.bindFramebuffer(36160,null);g.viewport(0,0,pw,ph);g.activeTexture(33984);g.useProgram(pr);g.uniform2f(uVp,vw,vh);g.bindVertexArray(vao);g.bindBuffer(B,iv);for(const k of[2929,2884,3089])g.disable(k);g.enable(3042);g.blendFuncSeparate(770,771,1,771);cn=0;bt=0;let lp=1;
for(let i=0;i<nf[1];i++){
const wu=u32(),fv=f32(),o=(nf[0]+i*160)>>2,tp=wu[o]|0,[rx,ry,rw,h0,cr,cg,cb,ca0,rad,sw,bl,op]=fv.subarray(o+1,o+13),ca=ca0*lp;
if(tp<2)q(rx,ry,rw,h0,cr,cg,cb,ca,tp&&(rad>.25||sw>0)?1:0,rad,sw);
else if(tp===4){const br=X(.5,bl),pd=X(br*2,1);q(rx-pd,ry-pd,rw+pd*2,h0+pd*2,cr,cg,cb,ca,2,rad,br,pd);}
else if(tp===2){const id=wu[o+13],[u0,v0,u1,v1]=fv.subarray(o+14,o+18);let tx=img.get(id);if(id&&tx==null){img.set(id,0);tI||(tI=al0(28));const src=rt?.createImage&&E("get_drawlist_texture_info")?.(eng,id,tI)&&rC(u32()[(tI>>2)+3]),g0=dg;if(src){const im=rt.createImage();im.onload=()=>!dn&&g0===dg&&(img.set(id,mkT(0,0,im)),dw("set_image_dimensions")?.(eng,id,im.width,im.height));im.src=src;}}tx&&ps(tx,rx,ry,rw,h0,ca0?cr:1,ca0?cg:1,ca0?cb:1,(ca0||1)*(op||1)*lp,u0,v0,u1||1,v1||1,3);}
else if(tp>4&&tp<7){fl();const sn=N(wu[o+21],16);for(let j=0,p0=wu[o+22]>>2;j<sn;j++,p0+=5)sP[j]=fv[p0],sC.set(fv.subarray(p0+1,p0+5),j*4);g.uniform1i(uSc,sn);g.uniform1fv(uSp,sP);g.uniform4fv(uCl,sC);q(rx,ry,rw,h0,cr,cg,cb,ca,tp+2,rad,fv[o+20]*.01745329);fl();st.gradientDraws++;}
else if(tp===3){const gn=wu[o+18],f0=fv[o+36],sz=f0||X(8,h0*.85),bx=f0?fv[o+37]:rx,by=f0?fv[o+38]:ry+h0*.8,qr=R(sz*2)/2||1,q0=qr*d,fn=E("rasterize_glyph_bitmap"),pf=E("get_drawlist_font_path");for(let j=0,k=wu[o+19]>>2;j<gn;j++,k+=5){const g0=u32(),f1=f32(),id=g0[k],px=f1[k+1],py=f1[k+2],fi=g0[k+3]&65535,up=g0[k+4],k0=`${fi}:${id}:${q0}`;let ge=gp.get(k0);if(ge==null){let fp=fP.get(fi);fp==null&&fP.set(fi,fp=fi?rC(pf?.(eng,fi)):"");let b=fp[4]===":"?rh(fp,id,qr,d):0;if(!b&&fn){rI||(rI=al0(32),rB=al0(rC0));const go=()=>fn(eng,fi,id,q0,rB,rC0,rI);let ok=go(),w=u32(),j0=rI>>2,rq=w[j0+6];if(!ok&&rq>rC0){const nb=u(dw("alloc")(rq));nb&&(fr(rB),rB=nb,rC0=rq,ok=go(),w=u32());}if(ok){const m=u8(),w1=w[j0],h1=w[j0+1],rg=w[j0+5],np=w1*h1;if(np&&np*(rg?4:1)<=rC0){const a0=rg?m.subarray(rB,rB+np*4):new U8(np*4).fill(255);for(let z=0;!rg&&z<np;z++)a0[z*4+3]=m[rB+z];b=[w1,h1,w[j0+2]|0,w[j0+3]|0,a0,rg];}}}gp.set(k0,ge=b?upG(b):0);}if(ge){const s=up?sz/up:1;ps(at,bx+px*s+ge[6],by+py*s-ge[7],ge[4],ge[5],cr,cg,cb,ca,ge[0],ge[1],ge[2],ge[3],ge[8]);st.textGlyphs++;}}}
else if(tp===10){fl();const p=cl.at(-1)||[0,0,vw,vh],x=X(p[0],rx),y=X(p[1],ry),c=[x,y,X(0,N(p[0]+p[2],rx+rw)-x),X(0,N(p[1]+p[3],ry+h0)-y)];cl.push(c);sc(c);}
else if(tp===11&&cl.length)fl(),cl.pop(),sc(cl.at(-1));
else if(tp===12)lo.push(lp),lp*=X(0,N(1,op)),st.layerCount++;
else if(tp===13&&lo.length)lp=lo.pop();
else if(tp===20)fl(),onHV?.({hostViewId:wu[o+23],rect:{x:rx,y:ry,width:rw,height:h0},opacity:op*lp});
}
fl();return{...st};
},destroy(){dn=1;rst();g.deleteProgram(pr);g.deleteVertexArray(vao);g.deleteBuffer(qv);g.deleteBuffer(iv);g.deleteTexture(wh);g.deleteTexture(at);for(const p of[rB,rI,tI])fr(p);}};
}
export async function createDongMinigameApp(o){
(!o||typeof o!="object")&&deny(IP);
const wp=validateStaticWasmPath(o.wasmPath),env=o.env||globalThis,{platform:pl,wasmApi:wa,runtimeApi:rt}=detectMinigamePlatform(env,o.platform),H=createMinigameHostImports({...o,env,runtimeApi:rt,platform:pl}),raw=await wa.instantiate(wp,H.imports),ex=(raw?.instance||raw)?.exports;
if(!ex?.memory?.buffer)throw Error(2);
H.attachMemory(ex.memory);ex._initialize?.();
const[,u32,,dv,,wB,wS,wZ,,rf,,,w,tSq,bind]=H._;
bind(ex,0);
const av=w("abi_version"),li=w("drawlist_layout_info");
av&&av()!==1&&deny("AbiVersionMismatch");
li&&wZ(96,p=>{if(u(li(p,24))<24||L.some((v,i)=>u32()[(p>>2)+i]!==v))throw Error(1);});
w("set_script_quota")?.(u(o.heapBytes||8<<20),u(o.arenaBytes||1<<19));
let W0=u(o.width)||375,H1=u(o.height)||667,D=X(1,+o.dpr||1),dead=0;
const eng=u(w("create")(W0,H1));if(!eng)throw Error(3);
bind(ex,eng);
const W=(k,...a)=>w(k)?.(eng,...a),cph=()=>W("commit_pending_hot_reload")|0,ci=w("call_tsfg_i32"),spk=p=>W("set_tpak_pubkey",p)|0,cv=o.canvas||rt?.createCanvas?.(),gl=o.gl||cv?.getContext?.("webgl2",{alpha:1}),R0=gl?mkGl(gl,rt,H,o.onHostView):null;
const mv=(e,b)=>{const t=(e?.touches||e?.changedTouches)?.[0];t&&W("mouse_move",t.clientX|0,t.clientY|0);b!=null&&W("mouse_button",0,b);},kb=(e,c)=>{const v=S(e?.value??"");wS(v,(p,n)=>c?W("text",p,n):W("text_editing",p,n,v.length,0));c&&(W("key",13,1),W("key",13,0));},evs=[["TouchStart",e=>mv(e,1)],["TouchMove",mv],["TouchEnd",e=>mv(e,0)],["TouchCancel",()=>mv(0,0)],["KeyboardInput",kb],["KeyboardConfirm",e=>kb(e,1)]],hook=p=>{if(rt)for(const[k,fn]of evs)rt[p+k]?.(fn);};
o.bindInput!==!1&&hook("on");
const ck=()=>{if(dead)throw Error(0);},sc=(k,s,r)=>(ck(),r&&R0?.resetDocumentCaches(),wS(s,(p,n)=>W(k,p,n)|0)),mc=(k,n,b)=>(ck(),wS(n,(p,l)=>wB(b,(q,m)=>W(k,p,l,q,m)|0))),ep=(k,b)=>(ck(),(b?wB:wZ)(b||0,(p,n)=>wZ(8,q=>({status:(b?W(k,p,n,q):W(k,q))|0,epoch:dv().getBigUint64(q,1)}))));
return Object.freeze({
platform:pl,mode:"single",wasmPath:wp,dynamicNativeCode:!1,enginePtr:eng,exports:ex,fontStats:H.fontStats,renderer:R0,
mountFile:(p,d)=>(ck(),H.mountFile(p,d)),loadHtml:s=>sc("load_html",s,1),loadStaticModule:s=>sc("load_static_module",s),
registerFont:(f,b,w0=400,i=0)=>(ck(),rf(f,b,w0,i)),loadTbc:(n,b)=>mc("load_tbc",n,b),hotReloadTbc:(n,b)=>mc("hot_reload_tbc",n,b),
callTsfg:(k,a=[])=>(ck(),wS(k,(p,n)=>wZ(8,op=>{H.clearLastTrap();const sq=tSq(),l=a.length,s=(l&&ci?ci(eng,p,n,l,a[0]|0,a[1]|0,op):W("call_tsfg",p,n,op))|0;return{status:s,value:dv().getBigInt64(op,1),trap:s&&tSq()!==sq?H.lastTrap:null};}))),
setTpakPublicKey:k=>(ck(),k?wB(k,spk):spk(0)),
mountTpak:b=>ep("mount_tpak",b),rollbackTpak:()=>ep("rollback_tpak",0),commitPendingHotReload:()=>(ck(),cph()),
prepareNativePatch:()=>({ok:!1,status:-100,code:-100,reason:CD}),applyNativePatch:()=>deny(CD),
getGcAllocCount:()=>(ck(),BI(W("get_gc_alloc_count")??0)),getLastTrap:()=>(ck(),{code:W("get_last_trap")|0,hostTrap:H.lastTrap}),
tickAndRender:()=>{ck();const status=W("tick")|0,stats=R0?.render(ex,eng,W0,H1,D)??null;cph();return{status,stats};},
resize:(a,b,d=D)=>(ck(),W0=X(1,a|0),H1=X(1,b|0),D=X(1,d),W("resize",W0,H1)|0),
flushPending:H.flushPending,getLogs:()=>H.logs.slice(),
destroy:()=>{if(dead)return;dead=1;hook("off");R0?.destroy();bind(ex,0);W("destroy");},
});
}
