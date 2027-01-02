/* GLSL for tk_light_render.cpp, 430 core. Light units: a surface shows
 * albedo * E, so E is irradiance / pi, and rays carry radiance. */

/* --- shared ---------------------------------------------------------------- */
static const char k_common[] = R"(#version 430 core
uniform vec3 u_eye; uniform mat3 u_cam; uniform mat4 u_vp; uniform mat4 u_pvp; uniform vec2 u_px; uniform vec2 u_tpx; uniform vec2 u_jit; uniform int u_frame; uniform float u_time;
uniform float u_crisp;      /* a pixel of the window in pixels of the world: maps are read that much sharper, u_jit and the steady picture bring it out */
const float PI_=3.14159265; const int TILE=48;      /* pixels of the window in a tile, see k_tiles_cs */
float sat(float x){ return clamp(x,0.0,1.0); }
float lum(vec3 c){ return dot(c,vec3(.2126,.7152,.0722)); }
float maxc(vec3 c){ return max(c.r,max(c.g,c.b)); }
vec3 toLin(vec3 c){ return pow(max(c,0.0),vec3(2.2)); }
vec3 toEnc(vec3 c){ return pow(max(c,0.0),vec3(1.0/2.2)); }
/* The set was painted near black; lamps make the dark now. u_lift brings its stone to what stone reflects, one number per arena, hue kept. */
uniform vec3 u_lift; vec3 lift(vec3 c,float k,float top){ return c*(k/(1.0+(k/top-1.0)*maxc(c))); }
vec3 stone(vec3 c,float k){ float l=max(lum(c),1e-4); float g=mix(1.0,clamp(pow(max(u_lift.z,1e-3)/l,.34),.55,1.9),smoothstep(.0006,.0045,l)*smoothstep(2.4,3.6,k)); float warm=smoothstep(.0,.35,(c.r-c.b)/max(maxc(c),1e-4)); return lift(mix(vec3(l),c,mix(.26,mix(.62,1.0,warm),smoothstep(.003,.050,maxc(c))))*g,k,u_lift.y); }      /* what hue the darkest paint has is noise; its light and shade are painted too strong for real lamps */
vec2 octE(vec3 n){ n/=max(abs(n.x)+abs(n.y)+abs(n.z),1e-8); vec2 p=n.z>=0.0?n.xy:(1.0-abs(n.yx))*vec2(n.x>=0.0?1.0:-1.0,n.y>=0.0?1.0:-1.0); return p*.5+.5; }
vec3 octD(vec2 e){ e=e*2.0-1.0; vec3 n=vec3(e,1.0-abs(e.x)-abs(e.y)); float t=max(-n.z,0.0); n.xy+=vec2(n.x>=0.0?-t:t,n.y>=0.0?-t:t); return normalize(n); }
/* z is metres along the view axis; uv is the picture position without jitter. */
vec3 wp(vec2 uv,float z){ return u_eye+u_cam*vec3((uv*2.0-1.0)*z,z); }
/* Torches. The console draws each as a flat picture of fire: that is light, not a surface. */
uniform int u_fires; uniform vec3 u_torch[8];
/* One of the flat spikes and trails of 1998 lies here (-1: none). to: from its middle to p */
uniform int u_sticks; uniform vec4 u_way[48]; uniform float u_wide[48]; int stick(vec2 p,out vec2 to){ for(int i=0;i<u_sticks;i++){ vec4 s=u_way[i]*u_px.xyxy; vec2 e=s.zw-s.xy,q=p-s.xy; to=q-e*clamp(dot(q,e)/max(dot(e,e),1e-3),0.0,1.0); float w=u_wide[i]*u_px.y; if(dot(to,to)<w*w) return i; } return -1; }
/* the pixel beside it */
ivec2 beside(vec2 p,int i,vec2 to){ vec2 e=(u_way[i].zw-u_way[i].xy)*u_px,y=normalize(vec2(-e.y,e.x)+1e-5); if(dot(to,y)<0.0) y=-y; return clamp(ivec2(p-to+y*(u_wide[i]*u_px.y+3.0)),ivec2(0),ivec2(u_px)-1); }
/* see-through letters: they are added to the picture like light, but they are none */
uniform int u_nhud; uniform vec4 u_hud[16]; bool letters(vec2 q){ for(int i=0;i<u_nhud;i++) if(all(greaterThanEqual(q,u_hud[i].xy))&&all(lessThan(q,u_hud[i].zw))) return true; return false; }
/* Hot spots and gradients painted into a tile, against the mean of the arena: real lamps make them now. */
float unlit(sampler2D t,vec2 uv,float mean){ vec2 s=vec2(textureSize(t,0)); vec4 b=textureLod(t,uv,max(log2(max(s.x,s.y))-2.3,0.0)); return clamp(pow(mean/max(lum(toLin(b.rgb/max(b.a,.2))),1e-4),.50),.34,1.45); }
/* The card a torch's fire is painted on is not in the mesh. What the console drew there, in front of the wall, is fire. */
bool flame(vec3 q,vec3 c){ if(c.r-c.b<.04&&maxc(c)<.50) return false; for(int i=0;i<u_fires;i++){ vec3 p=q-u_torch[i]; if(dot(p.xz,p.xz)<(c.r>.62&&c.g>.55?.60:.15)&&p.y>-.95&&p.y<1.1) return true; } return false; }
/* The same card adds its light to the wall behind it. */
bool behind(vec3 w){ vec3 d=normalize(w-u_eye); for(int i=0;i<u_fires;i++){ vec3 p=u_eye+d*length(u_torch[i]-u_eye)-u_torch[i]; if(dot(p.xz,p.xz)<.30&&p.y>-.95&&p.y<1.3) return true; } return false; }
/* m: mean and top of the picture in stops, w: the top of the fighters, whose skin must not burn out. look: gain, how far it adapts. */
float expose(vec4 m,vec2 look){ float e=min(exp2(clamp((-3.05-m.x)*look.y,-1.8,2.2)),max(exp2(1.15-m.z),.45))*look.x; return min(e,max(exp2(.10-m.w),.30)); }
uint pcg(uint v){ uint s=v*747796405u+2891336453u; uint w=((s>>((s>>28u)+4u))^s)*277803737u; return (w>>22u)^w; }
float rnd(inout uint s){ s=pcg(s); return float(s>>8)/16777216.0; }
uint seedAt(ivec2 p,uint k){ return pcg(uint(p.x)+pcg(uint(p.y)+pcg(uint(u_frame)+k*7919u))); }
float ign(vec2 p){ return fract(52.9829189*fract(dot(p,vec2(.06711056,.00583715)))); }
void basis(vec3 n,out vec3 t,out vec3 b){ float s=n.z>=0.0?1.0:-1.0, a=-1.0/(s+n.z), c=n.x*n.y*a; t=vec3(1.0+s*n.x*n.x*a,s*c,-s*n.x); b=vec3(c,s+n.y*n.y*a,-n.y); }
float h31(vec3 p){ p=fract(p*.1031); p+=dot(p,p.zyx+31.32); return fract((p.x+p.y)*p.z); }
#define noise3 noise_at      /* the language has a noise3 of its own, with another result */
float noise3(vec3 p){ vec3 i=floor(p),f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(mix(h31(i),h31(i+vec3(1,0,0)),f.x),mix(h31(i+vec3(0,1,0)),h31(i+vec3(1,1,0)),f.x),f.y),
             mix(mix(h31(i+vec3(0,0,1)),h31(i+vec3(1,0,1)),f.x),mix(h31(i+vec3(0,1,1)),h31(i+vec3(1,1,1)),f.x),f.y),f.z); }
)";
static const char k_lights[] = R"(
struct Light{ vec4 p; vec4 c; vec4 d; vec4 k; };          /* position radius | rgb haze | direction outer | inner range - - */
layout(std430,binding=3) readonly buffer LB{ Light lights[]; }; uniform int u_nlights;
/* A flash is as blue as the console's pixel, a hue no spark has: it burns as cold white, no brighter to the eye. */
vec3 burnt(vec3 c){ float k=smoothstep(.0,.35,(c.b-max(c.r,c.g*.72))/max(c.b,1e-4)-.58); return mix(c,vec3(.42,.60,1.0)*c.b*.62,k); }
vec3 lightE(Light l,vec3 at,out vec3 dir,out float dist){
  vec3 v=l.p.xyz-at; float d2=dot(v,v); dist=sqrt(d2); dir=v/max(dist,1e-4); float w=sat(1.0-pow(dist/l.k.y,4.0));
  float s=l.d.w<=-1.0?1.0:smoothstep(l.d.w,l.k.x,dot(-dir,l.d.xyz)); vec3 e=burnt(l.c.rgb)*(w*w*s/(d2+l.p.w*l.p.w+.12)); return e/(1.0+maxc(e)*.32); }
)";

/* --- ray tracing ------------------------------------------------------------ */
static const char k_trace[] = R"(
/* Uploads mix positions with integer metadata. Positive child indices and
 * layer flags have subnormal float encodings, leaves and colours can be NaNs.
 * Load those lanes as integers and reinterpret only the coordinates. */
struct Node{ ivec4 a,b; vec4 c,d; };
struct RayTri{ uvec4 origin,edge; vec4 other; };
layout(std430,binding=0) readonly buffer NB{ Node nodes[]; };
layout(std430,binding=1) readonly buffer TB{ RayTri tris[]; };   /* v0 info | e1 rgb | e2 - */
layout(std430,binding=2) readonly buffer UB{ vec4 uvs[]; };
uniform ivec2 u_roots; uniform sampler2DArray u_talb; uniform sampler2DArray u_tmat; uniform vec3 u_ambient; uniform float u_emission; uniform vec4 u_coal;      /* the floor that burns under a kill move: where, how far, how bright */
struct Hit{ float t; int tri; vec2 b; };
const int F_CUT=1024, F_GHOST=2048, F_ACTOR=4096, F_GONE=8192;       /* above the 10 layer bits */
vec2 uvAt(int i,vec2 b){ vec4 p=uvs[i*2]; vec2 q=uvs[i*2+1].xy; return p.xy*(1.0-b.x-b.y)+p.zw*b.x+q*b.y; }
float slab(vec3 lo,vec3 hi,vec3 o,vec3 r,float tm){ vec3 a=(lo-o)*r,b=(hi-o)*r; vec3 n=min(a,b),f=max(a,b); float x=max(max(n.x,n.y),max(n.z,0.0)),y=min(min(f.x,f.y),min(f.z,tm)); return x<=y?x:1e30; }
vec2 slabs(Node q,vec3 r,vec3 m,float tm){ vec3 a=intBitsToFloat(q.a.xyz)*r-m,b=intBitsToFloat(q.b.xyz)*r-m,c=q.c.xyz*r-m,d=q.d.xyz*r-m; vec3 n0=min(a,b),f0=max(a,b),n1=min(c,d),f1=max(c,d); float x0=max(max(n0.x,n0.y),max(n0.z,0.0)),y0=min(min(f0.x,f0.y),min(f0.z,tm)),x1=max(max(n1.x,n1.y),max(n1.z,0.0)),y1=min(min(f1.x,f1.y),min(f1.z,tm)); return vec2(x0<=y0?x0:1e30,x1<=y1?x1:1e30); }
Hit trace(vec3 o,vec3 d,float tmin,float tmax,bool any){
  Hit h=Hit(tmax,-1,vec2(0)); vec3 r=1.0/mix(d,vec3(1e-9),lessThan(abs(d),vec3(1e-9))); int st[32]; int n=0;
  vec3 m=o*r; const int END=0x7FFFFFFF; int i=END; if(u_roots.y>=0) i=u_roots.y; if(u_roots.x>=0){ if(i!=END) st[n++]=i; i=u_roots.x; }
  while(i!=END){
    while(i>=0&&i!=END){ Node q=nodes[i]; vec2 a=slabs(q,r,m,h.t); int ca=q.a.w, cb=q.b.w; bool A=a.x<1e29, B=a.y<1e29;
      if(A&&B){ bool s=a.x<=a.y; if(n<31) st[n++]=s?cb:ca; i=s?ca:cb; } else if(A) i=ca; else if(B) i=cb; else i=n>0?st[--n]:END; }
    if(i<0){ int v=~i, first=v>>3, c=v&7;
      for(int k=first;k<first+c;k++){ RayTri q=tris[k]; vec3 e=uintBitsToFloat(q.edge.xyz), f=q.other.xyz; vec3 p=cross(d,f); float det=dot(e,p); if(abs(det)<1e-12) continue; int info=int(q.origin.w); if((info&F_ACTOR)!=0&&det>0.0) continue;      /* limbs overlap: only what a ray enters stops it */
        float id=1.0/det; vec3 s=o-uintBitsToFloat(q.origin.xyz); float u=dot(s,p)*id; if(u<0.0||u>1.0) continue; vec3 w=cross(s,e); float v2=dot(d,w)*id; if(v2<0.0||u+v2>1.0) continue;
        float t=dot(f,w)*id; if(t<tmin||t>=h.t) continue;
        if(any&&((info&F_GHOST)!=0||(det>0.0&&(info&F_GONE)!=0))) continue;      /* from inside a pillar (hidden while the camera is behind it) the way is free */
        if((info&F_CUT)!=0&&textureLod(u_talb,vec3(uvAt(k,vec2(u,v2)),float(info&1023)),0.0).a<.5) continue;
        h=Hit(t,k,vec2(u,v2)); if(any) return h; }
      i=n>0?st[--n]:END; } }
  return h; }
struct Surf{ vec3 p,n,alb,emi; float rough,metal; bool actor,back,gone; };
Surf surfAt(vec3 o,vec3 d,Hit h,float lod){ Surf s; RayTri q=tris[h.tri]; vec3 e=uintBitsToFloat(q.edge.xyz),f=q.other.xyz; int info=int(q.origin.w);
  s.p=o+d*h.t; s.n=normalize(cross(e,f)); s.back=(info&(F_ACTOR|F_CUT))==0&&dot(s.n,d)<0.0; if(dot(s.n,d)>0.0) s.n=-s.n; vec3 uv=vec3(uvAt(h.tri,h.b),float(info&1023));
  vec4 t=textureLod(u_talb,uv,lod), m=textureLod(u_tmat,uv,max(lod-1.0,0.0)); vec4 c=unpackUnorm4x8(q.edge.w);
  s.actor=(info&F_ACTOR)!=0; s.gone=(info&F_GONE)!=0; vec3 k=min(toLin(t.rgb)*c.rgb*2.0,vec3(1)); s.alb=min(s.actor?lift(k,1.35,1.0):t.a>.9?k:stone(k,u_lift.x),vec3(.90)); s.emi=toLin(t.rgb)*m.a*u_emission; s.rough=m.r; s.metal=m.g; if(u_coal.w>0.0&&!s.actor&&s.n.y>.8&&s.p.y<.25) s.emi+=vec3(1.0,.075,.016)*(u_coal.w*(1.0-smoothstep(.25,1.1,length(s.p.xz-u_coal.xy)/u_coal.z))); return s; }
vec3 cosDir(vec3 n,inout uint s){ float a=6.2831853*rnd(s),r=rnd(s),q=sqrt(r); vec3 t,b; basis(n,t,b); return normalize(t*(cos(a)*q)+b*(sin(a)*q)+n*sqrt(max(0.0,1.0-r))); }
bool open(vec3 o,vec3 n,Light l,inout uint s){ vec3 c=l.p.xyz-o; vec3 w=normalize(c),t,b; basis(w,t,b); float a=6.2831853*rnd(s),r=l.p.w*sqrt(rnd(s)); vec3 q=c+(t*cos(a)+b*sin(a))*r;
  float len=length(q); vec3 d=q/len; if(dot(d,n)<=0.0) return false; return trace(o,d,.004,max(len-l.p.w*.6-.03,.01),true).tri<0; }
/* One shadow ray to a lamp picked by how much it could give. */
vec3 direct(vec3 p,vec3 n,inout uint s){ float tot=0.0,w0=0.0; vec3 e0=vec3(0); int k=-1;
  for(int i=0;i<u_nlights;i++){ vec3 d; float r; vec3 e=lightE(lights[i],p,d,r); e*=max(dot(n,d),0.0); float w=lum(e); tot+=w; if(w>0.0&&rnd(s)*tot<=w){ k=i; w0=w; e0=e; } }
  if(k<0||!open(p+n*.004,n,lights[k],s)) return vec3(0); return e0*(tot/w0); }
vec3 sky(vec3 d){ return u_ambient*(.55+.45*d.y); }
)";

/* --- burning gas ------------------------------------------------------------- */
/* A loop of simulated fire (tools/remaster/fire) stands on every torch, turned to whoever looks: the camera, or a
 * puddle that mirrors it. */
static const char k_flame[] = R"(
uniform sampler2DArray u_gas,u_drift; uniform vec4 u_loop;       /* pictures, texels across, texels up, how far apart two sheets stand */
uniform vec4 u_foot[8]; uniform float u_moment[8]; uniform vec2 u_tall;      /* where it burns, 0 when the game hides it | picture of the loop | metres across and up */
/* q: 0..1 across and up. Pictures are moved along with the gas to the moment between them. */
float gas(vec2 q,float f,float lod){ float i=floor(f),k=f-i; vec2 uv=vec2(q.x,1.0-q.y); float a=mod(i,u_loop.x),b=mod(i+1.0,u_loop.x); vec2 m=(textureLod(u_drift,vec3(uv,a),0.0).rg*2.0-1.0-1.0/255.0)*64.0/u_loop.yz;
  float x=mix(textureLod(u_gas,vec3(uv-m*k,a),lod).r,textureLod(u_gas,vec3(uv+m*(1.0-k),b),lod).r,k); return x*x*sqrt(x); }
/* Glowing soot: deep orange where it is thin, nearly white where one looks through a lot of it. */
vec3 hot(float e){ return (1.0-exp(-e*vec3(3.4,1.00,.16)))*vec3(1.0,.50+.34*smoothstep(.25,2.0,e),.16+.40*smoothstep(.8,3.5,e)); }
/* What burns along o + d*z up to z = far. */
vec3 torches(vec3 o,vec3 d,float far,float lod){ vec3 L=vec3(0); float len=length(d);
  for(int i=0;i<u_fires;i++){ vec4 b=u_foot[i]; vec2 h=o.xz-b.xz; float r=length(h); if(b.w<=0.0||r<.3) continue; h/=r; float c=dot(d.xz,h), z=-r/min(c,-1e-5); if(c>-1e-4||z>far+.1/len) continue;
    vec3 q=o+d*z-b.xyz; vec2 p=vec2(dot(q.xz,vec2(-h.y,h.x)),q.y/u_tall.y); if(p.y<0.0||p.y>1.0||abs(p.x)>u_tall.x*.5+u_loop.w) continue; float soft=sat((far-z)*len/.10+.5)*(1.0-smoothstep(.90,1.0,p.y)); if((i&1)==1) p.x=-p.x;
    float e=0.0; for(int k=0;k<2;k++){ vec2 s=vec2((p.x+(k==0?u_loop.w:-u_loop.w))/u_tall.x*(k==0?1.0:-1.0)+.5,p.y); if(s.x>0.0&&s.x<1.0) e+=gas(s,u_moment[i]+float(k)*u_loop.x*.43,lod)*smoothstep(0.0,.05,min(s.x,1.0-s.x)); if(u_loop.w<=0.0) break; }
    float low=u_loop.w>0.0?smoothstep(.09,.17,p.y):1.0; L+=hot(e*mix(.30,1.5,low))*(b.w*soft*mix(.25,1.0,low)); }      /* a fire of two sheets stands in a basket: between the bars one sees its embers, not a lit window */
  return L; }
)";

/* --- light probes: what every point of the room receives after many bounces --- */
static const char k_probe[] = R"(
layout(std430,binding=4) buffer PB{ vec4 probes[]; }; uniform vec3 u_glo,u_gstep; uniform ivec3 u_gn;     /* per probe: r g b = mean light and its direction | weight count - - */
int probeAt(ivec3 c){ return ((c.y*u_gn.z+c.z)*u_gn.x+c.x)*4; }
vec3 room(vec3 p,vec3 n){ vec3 f=(p+n*.22-u_glo)/u_gstep; ivec3 b=ivec3(clamp(floor(f),vec3(0),vec3(u_gn-2))); vec3 r=clamp(f-vec3(b),0.0,1.0); vec3 S=vec3(0); float W=1e-4;
  for(int i=0;i<8;i++){ ivec3 k=ivec3(i&1,(i>>1)&1,i>>2); int a=probeAt(b+k); vec4 q=probes[a+3]; vec3 t=mix(1.0-r,r,vec3(k)); vec3 to=u_glo+vec3(b+k)*u_gstep-p; float c=dot(to,n)/max(length(to),1e-3)*.5+.5; float w=(t.x*t.y*t.z+1e-4)*(c*c+.06)*q.x; if(w<=0.0) continue;
    vec4 e=vec4(1,n*2.0); S+=w*max(vec3(dot(probes[a],e),dot(probes[a+1],e),dot(probes[a+2],e)),0.0); W+=w; } return S/W; }
/* light that arrives at p from direction d */
vec3 toward(vec3 p,vec3 n,vec3 d){ vec3 f=(p+n*.22-u_glo)/u_gstep; ivec3 b=ivec3(clamp(floor(f),vec3(0),vec3(u_gn-2))); vec3 r=clamp(f-vec3(b),0.0,1.0); vec4 R=vec4(0),G=vec4(0),B=vec4(0); float W=1e-4;
  for(int i=0;i<8;i++){ ivec3 k=ivec3(i&1,(i>>1)&1,i>>2); int a=probeAt(b+k); vec3 t=mix(1.0-r,r,vec3(k)); vec3 to=u_glo+vec3(b+k)*u_gstep-p; float c=dot(to,n)/max(length(to),1e-3)*.5+.5; float w=(t.x*t.y*t.z+1e-4)*(c*c+.06)*probes[a+3].x; if(w<=0.0) continue; R+=w*probes[a]; G+=w*probes[a+1]; B+=w*probes[a+2]; W+=w; }
  vec4 e=vec4(1,d*2.6)/W; return max(vec3(dot(R,e),dot(G,e),dot(B,e)),0.0); }
vec3 roomAll(vec3 p){ vec3 f=(p-u_glo)/u_gstep; ivec3 b=ivec3(clamp(floor(f),vec3(0),vec3(u_gn-2))); vec3 r=clamp(f-vec3(b),0.0,1.0); vec3 S=vec3(0); float W=1e-4;
  for(int i=0;i<8;i++){ ivec3 k=ivec3(i&1,(i>>1)&1,i>>2); int a=probeAt(b+k); vec3 t=mix(1.0-r,r,vec3(k)); float w=(t.x*t.y*t.z+1e-4)*probes[a+3].x; S+=w*vec3(probes[a].x,probes[a+1].x,probes[a+2].x); W+=w; } return S/W; }
)";
/* Every ray is a task of its own, its light waits behind the probes; k_gather_cs then sums up. */
static const char k_probe_rays[] = R"(
layout(local_size_x=32) in; const int N=20; int count(){ return u_gn.x*u_gn.y*u_gn.z; }
vec3 ray(int id,int i){ uint s=seedAt(ivec2(id,7),3u); float t0=rnd(s),t1=rnd(s), z=1.0-2.0*fract((float(i)+t0)/float(N)), f=6.2831853*fract(float(i)*.61803399+t1), q=sqrt(max(0.0,1.0-z*z)); return vec3(q*cos(f),z,q*sin(f)); }
)";
static const char k_probe_cs[] = R"(
uniform int u_fresh;   /* No indirect light until the first gather has populated this room. */
void main(){ int k=int(gl_GlobalInvocationID.x), id=k/N; if(id>=count()) return; ivec3 c=ivec3(id%u_gn.x,id/(u_gn.x*u_gn.z),(id/u_gn.x)%u_gn.z); uint s=seedAt(ivec2(k,7),4u); vec3 o=u_glo+vec3(c)*u_gstep, d=ray(id,k%N); Hit h=trace(o,d,.001,30.0,false); vec4 L=vec4(0,0,0,1);
  if(h.tri<0) L.rgb=sky(d); else { Surf p=surfAt(o,d,h,4.5); if(p.back) L.a=0.0; else { vec3 bounce=u_fresh!=0?vec3(0):room(p.p,p.n); L.rgb=min(p.emi*.65+p.alb*(direct(p.p,p.n,s)+bounce),vec3(8)); } } probes[count()*4+k]=L; })";
static const char k_gather_cs[] = R"(
uniform int u_fresh; uniform float u_quick;      /* the least a new picture counts */
void main(){ int id=int(gl_GlobalInvocationID.x); if(id>=count()) return; int a=id*4; vec4 R=vec4(0),G=vec4(0),B=vec4(0); float back=0.0; for(int i=0;i<N;i++){ vec4 L=probes[count()*4+id*N+i]; back+=1.0-L.a; vec4 e=vec4(1,ray(id,i)); R+=L.r*e; G+=L.g*e; B+=L.b*e; }
  float n=max(float(N)-back,1.0); vec4 w=u_fresh!=0?vec4(0):probes[a+3]; w.y=min(w.y+1.0,48.0); float k=max(1.0/w.y,max(.021,u_quick)), ok=back>float(N)*.3?0.0:1.0; w.x=mix(w.x,ok,k);
  if(ok>0.0){ probes[a]=u_fresh!=0?R/n:mix(probes[a],R/n,k); probes[a+1]=u_fresh!=0?G/n:mix(probes[a+1],G/n,k); probes[a+2]=u_fresh!=0?B/n:mix(probes[a+2],B/n,k); } else if(u_fresh!=0) probes[a]=probes[a+1]=probes[a+2]=vec4(0); probes[a+3]=w; })";

/* --- material buffer -------------------------------------------------------- */
static const char k_mesh_vs[] = R"(
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_q; layout(location=2) in vec3 a_n; layout(location=3) in vec2 a_uv; layout(location=4) in vec4 a_c; layout(location=5) in float a_fade;
out V{ vec3 w; vec3 q; vec3 n; vec2 uv; vec3 c; } o; invariant gl_Position;
void main(){ o.w=a_p; o.q=a_q; o.n=a_n; o.uv=a_uv; o.c=a_c.rgb*(a_fade*(255.0/128.0)); vec4 p=u_vp*vec4(a_p,1); p.xy+=u_jit*2.0*p.w; gl_Position=a_fade<-.5?vec4(0,0,-2,1):p; })";
static const char k_gbuf_fs[] = R"(
uniform float u_mark;      /* .06 on the one who has the kill move */
in V{ vec3 w; vec3 q; vec3 n; vec2 uv; vec3 c; } i;
layout(location=0) out vec4 o_n; layout(location=1) out vec4 o_a; layout(location=2) out vec4 o_m; layout(location=3) out vec4 o_v; layout(location=4) out float o_z; layout(location=5) out vec4 o_g;
uniform sampler2DArray u_grain; uniform float u_grain_m[14]; uniform int u_near;      /* bare materials close up; which of them, -1 none, 99 a fighter */
uniform sampler2D u_scene,u_depth,u_alb,u_nrm,u_mat,u_gain,u_bare; uniform int u_has,      /* 1 a picture, 2 maps, 4 the finished bare surface */
  u_body,u_half,u_side; uniform vec2 u_texels; uniform float u_relief,u_baked; uniform vec2 u_post; uniform float u_wetfloor,u_alight; uniform int u_kind,u_shut;
/* The set is drawn twice: DEEP finds what stands in front, SEEN paints that alone. What a shader writes besides its colours keeps the card from leaving out what is hidden by itself. */
#ifdef SEEN
layout(early_fragment_tests) in;
#define OPEN(d)
#else
layout(r32i,binding=5) uniform coherent iimage2D i_open;
/* Overlapping cutouts can reach the same pixel in any order. */
#define OPEN(d) imageAtomicMin(i_open,px,d)
#endif
/* how far the picture is faded | light that burns in front of the set: weight, place, area, colour */
layout(std430,binding=5) buffer FB{ uint f_w,f_x,f_y,f_z,f_area,f_r,f_g,f_b; }; uniform float u_show; uniform int u_ownfx; struct Lamp{ vec4 p,c,d,k; }; layout(std430,binding=3) readonly buffer QB{ Lamp lamps[]; };      /* as LB in k_lights */
/* The corners carry light the artists painted in 1998. Most of it goes: real light takes over, the hue stays. */
vec3 unpaint(vec3 c,float keep){ if(u_body!=0&&(u_has&1)!=0) return vec3(.90);      /* a fighter's corners hold no paint, only the lamps of the moment he was first seen: what the skin looks like is all in the picture */
  float v=lum(c); vec3 tint=mix(vec3(1),c/max(v,1e-3),(u_body!=0?.75:(u_has&4)!=0?.13:.36)*smoothstep(.02,.16,v)); return tint*.95*pow(max(v,.02)/.95,keep); }
float n2(vec2 p){ vec2 a=floor(p),f=fract(p); f=f*f*(3.0-2.0*f); return mix(mix(h31(vec3(a,1)),h31(vec3(a+vec2(1,0),1)),f.x),mix(h31(vec3(a+vec2(0,1),1)),h31(vec3(a+vec2(1,1),1)),f.x),f.y); }
/* What years of damp and dirt did, laid out in the world so that no picture shows twice. w: place, h: height against the stone around it (<0 a joint), c: linear colour. */
void age(vec3 w,vec3 N,float h,float wetf,inout vec3 c,inout vec3 nd,inout float rough,inout float metal,inout float ao){
  bool up=N.y>.8, wall=abs(N.y)<.5, clay=u_near==0||u_near==1||u_near==2||u_near==3||u_near==8, glaze=u_near==6||u_near==9, steel=u_near==4||u_near==5, pad=u_near==7;
  float a=floor(atan(N.z,N.x)*2.5465+.5)*.3927,s=dot(w.xz,vec2(-sin(a),cos(a))),cav=sat(-h*3.2),top=sat(h*3.0); vec2 q=wall?vec2(s+a*3.0,w.y):w.xz+N.y*7.0;
  if(u_near<0&&!up) return; float keep=wall&&!steel&&u_near!=6?1.0-smoothstep(.22,.34,rough):0.0,r0=rough,m0=metal; vec3 c0=c,n0=nd;      /* a looking-glass, a sign and a poster stay what they are */
  float big=n2(q*.8+3.0),mid=n2(q*2.7+11.0),sml=n2(q*9.0),mark=pad?smoothstep(.50,.75,(c.r-max(c.g,c.b))/max(c.r,1e-4)):0.0; cav*=1.0-mark; vec2 far=abs(w.xz); float edge=max(far.x,far.y),nook=min(far.x,far.y);
  if(u_near==8) c=max(c,vec3(.088,.078,.066)*(.45+.9*mid)*smoothstep(.03,.16,-h));      /* lime in the joints, not a black line */
  else c*=1.0-(glaze?.70:pad?.15:.45)*cav; if(pad){ c*=pow(clamp(lum(c)/.36,.05,1.0),-.25); float up_=clamp(.25/max(c.r,.02),1.0,4.0); c*=mix(vec3(1),vec3(up_,1.0+.15*(up_-1.0),1.0+.10*(up_-1.0)),mark); ao=mix(ao,1.0,mark*.7); }      /* padding is cloth: its picture has the shade of the seams in it already, stains are brown and not holes, and the red hands of 1998 are as bright as the wall they are on */
  c*=(glaze&&up?mix(vec3(.58,.50,.38),vec3(1),smoothstep(.34,.60,big*.55+mid*.30+sml*.15)):vec3(1))*((pad?.80:wall?1.16:glaze?.98:1.05)+.50*(big*.6+mid*.4))*mix(vec3(1.10,1.0,.86),vec3(.92,1.0,1.07),smoothstep(.25,.75,mid)); c*=1.0+.22*top*(1.0-metal); ao*=1.0-(pad?.10:.35)*cav;
  if(steel){ rough=mix(rough,.24,top*.7); metal=max(metal,.75*top); rough=mix(rough,.85,cav*.7); } else if(glaze) rough=mix(mix(rough,min(rough,.36+.14*sml),.75),.85,cav); else if(pad) rough=mix(max(rough,.62),.42,mark*.8); else rough=mix(rough,.90,.5*cav);
  float dirt=0.0,wet=0.0,red=0.0;
  if(wall){ for(int k=0;k<2;k++){ float f=k==0?3.3:11.0,x=s*f+a*5.0+.35*n2(vec2(s*2.0,w.y*2.3))+.16*n2(vec2(s*9.0,w.y*8.0)),i=floor(x),r=h31(vec3(i,a,k)),v=h31(vec3(i,a+3.0,k+5)),y0=.5+3.6*v,d=y0-w.y,l=.5+2.2*r; x=(x-i-.5)/(.13+.22*r)/(1.0-.45*sat(d/l));      /* runs down from some leak, narrower as it goes */
      wet=max(wet,step(.35,h31(vec3(i,9.0,a+k)))*exp(-x*x)*smoothstep(-.02,.22,d+.12*sml)*(1.0-smoothstep(.35,1.0,d/l))*(.65+.35*n2(vec2(s*60.0,w.y*3.0)))); } wet*=pad?.6:1.0; red=wet*smoothstep(.50,.62,n2(vec2(s*.9+20.0,w.y*.35)));
    float rise=smoothstep(-.10,.16,.02+.40*n2(vec2(s*2.3,7.0))+.14*sml-w.y); wet=max(wet,rise*.4); dirt=max(rise*.35,smoothstep(2.7,3.7,nook+.5*mid-.25)*.35); }
  else if(up){ dirt=smoothstep(2.7,3.8,edge+.9*mid-.45)*.65; }
  c*=mix(vec3(1),vec3(.42,.36,.28),dirt); rough=mix(rough,.88,dirt*.5*(1.0-wet));
  wet*=wall?min(wetf*1.3,1.0):1.0; float p=0.0,soak=wet;
  if(up&&wetf>0.0){ float d=(noise3(vec3(w.xz*1.15,3.0))*.62+noise3(vec3(w.xz*3.7,9.0))*.28+sml*.10)-mix(.76,steel?.60:glaze?.61:.59,wetf)-h*(steel?1.1:glaze?.95:.65); p=smoothstep(.0,.035,d)*smoothstep(.30,.50,wetf); wet=max(smoothstep(-.28,.0,d),.42*smoothstep(.45,1.0,wetf)*(1.0-.6*cav)); soak=pad?smoothstep(-.28,.0,d+h*.65):wet; }      /* water stands where the ground is low; a dark rim soaks round it */
  c*=mix(vec3(1),clay?(wall?vec3(.34,.31,.27):vec3(.56,.53,.50)):vec3(glaze&&up?.80:.60,glaze&&up?.78:.59,glaze&&up?.72:.56),soak)*mix(vec3(1),vec3(1.25,.42,.30),red*.75); rough=mix(rough,pad?.5:clay?(up?.15:.24):(wall?.32:.15),wet*.9); nd=normalize(mix(nd,N,wet*.25));
  float see=normalize(u_eye-w).y; see=smoothstep(.45,.95,see); rough=mix(rough,.09,p); nd=normalize(mix(nd,N,p*.88)); c=mix(c,vec3(.105,.108,.112)*(1.0-.6*see)+c*mix(.10,.62,see),p*(glaze?.50:1.0)); metal=mix(metal,(glaze?.36:.80)*(1.0-.7*see),p); ao=mix(ao,1.0,p*.7);      /* what stands above it shows in it, from straight above one sees the floor */
  c=mix(c,c0,keep); nd=normalize(mix(nd,n0,keep)); rough=mix(rough,r0,keep); metal=mix(metal,m0,keep); }
/* Brightness and slope of a bare material at q metres. Two shifted looks at the tile, so that it never shows as one. */
vec3 grain(vec2 q,vec2 dx,vec2 dy,int L){ float m=1.0/u_grain_m[L]; q*=m; dx*=m; dy*=m; float k=n2(q*.41+float(L)*7.3)*7.0,i=floor(k),f=k-i; vec2 a=sin(vec2(3.1,7.7)*i),b=sin(vec2(3.1,7.7)*(i+1.0));
  vec3 u=textureGrad(u_grain,vec3(q+a,float(L)),dx,dy).rgb,v=textureGrad(u_grain,vec3(q+b,float(L)),dx,dy).rgb; vec3 c=mix(u,v,smoothstep(.25,.75,f-.25*(u.r-v.r)))-128.0/255.0; return vec3(c.r*2.0,c.gb*(255.0/127.0)); }
void main(){
  vec2 frag=gl_FragCoord.xy-u_jit*u_px; vec2 suv=frag/u_px; ivec2 px=clamp(ivec2(frag),ivec2(0),ivec2(u_px)-1); float z=gl_FragCoord.w>0.0?1.0/gl_FragCoord.w:0.0;
  float sz=texelFetch(u_depth,px,0).r/512.0; vec3 src=texelFetch(u_scene,px,0).rgb; bool own=true;
  vec3 dwx=dFdx(i.w),dwy=dFdy(i.w); float w0=gl_FragCoord.w; vec2 dw=vec2(dFdx(w0),dFdy(w0)), dux=dFdx(i.uv), duy=dFdy(i.uv), twx=dFdx(i.uv*w0), twy=dFdy(i.uv*w0); vec3 cwx=dFdx(i.c*w0), cwy=dFdy(i.c*w0);
  vec3 vw=u_eye-i.w; vec3 V=dot(vw,vw)>1e-12?normalize(vw):vec3(0,0,1); vec3 gc=cross(dwx,dwy); vec3 G=dot(gc,gc)>1e-12?normalize(gc):(dot(i.n,i.n)>1e-12?normalize(i.n):V); if(dot(G,V)<0.0) G=-G;
  if(sz<-.0005) discard;                                                     /* health bars and letters stay on top */
  /* The console could not draw black: such texels are holes in the picture. The maps know which are real openings.
   * Both are read finer than the pixel, so wire mesh thins out over the jittered frames instead of closing up. */
  float fine=0.0; if((u_has&1)!=0){ vec2 ts=vec2(textureSize(u_alb,0))*u_crisp,fx=dux*ts,fy=duy*ts; fine=max(.5*log2(max(dot(fx,fx),dot(fy,fy))+1e-8)-2.5,0.0); }
  vec4 U=(u_has&1)!=0?textureLod(u_alb,i.uv,fine):vec4(0); float open=(u_has&2)!=0?textureLod(u_gain,i.uv,fine).r:U.a*.5;
  if((u_has&2)!=0&&u_body==0&&u_kind==0&&fine<1.0){ vec2 e=1.0/vec2(textureSize(u_gain,0)); vec4 c=vec4(textureLod(u_gain,i.uv+e*vec2(5,1),0.).r,textureLod(u_gain,i.uv-e*vec2(5,1),0.).r,textureLod(u_gain,i.uv+e*vec2(-1,5),0.).r,textureLod(u_gain,i.uv-e*vec2(-1,5),0.).r);
    if(min(min(c.x,c.y),min(min(c.z,c.w),open))<.12&&max(max(c.x,c.y),max(max(c.z,c.w),open))>.12){ float a=0.0,w=0.0; for(int k=0;k<24;k++){ float t=float(k)*2.39996,r=sqrt((float(k)+.5)/24.0)*4.6,g=exp(-r*r*.14); a+=g*smoothstep(.04,.20,textureLod(u_gain,i.uv+e*vec2(cos(t),sin(t))*r,0.).r); w+=g; } open=mix(a/w>.44?.5:0.0,open,sat(fine)); } } bool front=u_body!=0||gl_FrontFacing==(u_side>0), solid=(u_has&2)!=0&&(open>.12||u_shut!=0), painted=(u_has&1)!=0&&U.a<.92&&solid&&u_body==0;
  if((u_has&1)!=0&&!solid&&(U.a<.5||(u_has&2)!=0)){ if(U.a>=.5||u_kind!=0||((u_has&2)!=0&&u_body==0)) { OPEN(int(min(z,39.0)*800.0)); } discard; }      /* the console painted this opening shut: the search for missing things must know */
  if(!front||(u_kind==3&&u_fires>0)) discard;                                                /* real fire takes its place */
  vec3 due=min(U.rgb*i.c,1.0); if(u_post.x>0.0) due=min(due*u_post.x,1.0); if(u_post.y>0.0) due=pow(due,vec3(1.0/u_post.y));      /* what the console shows here if nothing burns in front */
  bool burns=u_fires>0&&u_body==0&&sz>.001&&z>sz+.03&&flame(wp(suv,sz),src);
  if(!burns){ float tol=.03+.02*z; bool half_=u_half!=0; own=!half_&&!painted&&sz>.001&&abs(sz-z)<=tol; if(half_) painted=painted&&U.a<.5;
    if(!own&&(sz<=.001||sz>z)){ bool there=false; float k=u_px.y/1080.0*(half_?3.0:1.0),q=tol*(half_?5.0:2.0);    /* the console saw past this: fine for a rounded or softened edge, not for a surface it never drew */
      for(int a=0;a<24&&!there;a++){ float t=float(a%8)*.7854,r=(a<8?1.5:a<16?4.0:8.0)*k; float e=texelFetch(u_depth,clamp(px+ivec2(vec2(cos(t),sin(t))*r),ivec2(0),ivec2(u_px)-1),0).r/512.0; there=e>.001&&abs(e-z)<q; }
      if(!there&&u_body==0&&solid&&!half_){        /* black paint the console could not draw: if it drew the rest of this plane anywhere near, the paint is there too */
        int hit=0; for(int a=0;a<40&&hit<2;a++){ float t=float(a)*2.39996,r=(9.0+float(a)*3.0)*u_px.y/1080.0; vec2 v=vec2(cos(t),sin(t))*r; ivec2 q_=px+ivec2(v); if(any(lessThan(q_,ivec2(0)))||any(greaterThanEqual(q_,ivec2(u_px)))) continue; float pz=1.0/max(w0+dot(dw,v),1e-4),e=texelFetch(u_depth,q_,0).r/512.0; hit+=int(e>.001&&abs(e-pz)<.02+.006*pz); }
        there=hit>1; }
      if(!there&&sz<=.001&&u_body==0&&!half_&&(u_has&1)!=0){        /* polygons the game clipped itself come without depth: the same picture at the same place says that it drew them */
        float yes=0.0,no=0.0;
        for(int a=0;a<40&&yes<6.0;a++){ float t=float(a)*2.39996,r=float(a)*4.5*u_px.y/1080.0; vec2 v=vec2(cos(t),sin(t))*r; ivec2 q_=px+ivec2(v); if(any(lessThan(q_,ivec2(0)))||any(greaterThanEqual(q_,ivec2(u_px)))) continue; if(texelFetch(u_depth,q_,0).r!=0.0) continue; v=vec2(q_-px); float w1=max(w0+dot(dw,v),1e-4); vec2 uv_=(i.uv*w0+twx*v.x+twy*v.y)/w1; if(any(lessThan(uv_,vec2(0)))||any(greaterThan(uv_,vec2(1)))) continue;
          vec3 d_=min(textureLod(u_alb,uv_,fine+2.0).rgb*max((i.c*w0+cwx*v.x+cwy*v.y)/w1,0.0),1.0); if(u_post.x>0.0) d_=min(d_*u_post.x,1.0); if(u_post.y>0.0) d_=pow(d_,vec3(1.0/u_post.y)); d_*=u_show; vec3 e_=texelFetch(u_scene,q_,0).rgb; float m=max(maxc(d_),maxc(e_)); if(m<.045) continue; if(maxc(abs(d_-e_))<.03+.30*m) yes+=1.0; else no+=1.0; }
        there=yes>3.0&&yes>no*.45; }
      if(!there&&u_body==0&&solid&&!half_&&z<3.4&&abs(G.y)<.2){ float off=dot(G,u_eye-i.w); there=off>1.6+.4*fract(52.98*fract(dot(vec2(px),vec2(.0671106,.00583715)))+float(u_frame&63)*.618);      /* the game drops a wall's polygons 2.4 m in front of the camera and leaves a stump: here it runs on out of the picture */
        for(int a=0;a<5&&!there;a++){ float pz=2.55+.25*float(a); vec2 q_=vec2(px)+dw*((1.0/pz-w0)/max(dot(dw,dw),1e-14)); if(any(lessThan(q_,vec2(0)))||any(greaterThanEqual(q_,u_px))) continue; float e=texelFetch(u_depth,ivec2(q_),0).r/512.0; there=e>.001&&abs(e-pz)<.02+.012*pz; } }      /* so does one that runs close by the camera, if the game drew its far end */
      if(!there&&!(painted&&sz<=.001)) discard; }
    if(own){ vec4 e=vec4(texelFetch(u_depth,max(px-ivec2(1,0),ivec2(0)),0).r,texelFetch(u_depth,min(px+ivec2(1,0),ivec2(u_px)-1),0).r,texelFetch(u_depth,max(px-ivec2(0,1),ivec2(0)),0).r,texelFetch(u_depth,min(px+ivec2(0,1),ivec2(u_px)-1),0).r)/512.0; own=all(lessThan(abs(e-z),vec4(tol*3.0))); } } else own=false;   /* its colour only counts away from outlines */
  /* a second literal: the compiler takes 16000 characters in one )" R"( */
#ifdef DEEP
}
#else
  vec3 N=dot(i.n,i.n)>1e-12?normalize(i.n):G; if(dot(N,G)<0.0) N=-N; if(u_body!=0) N=normalize(mix(N,V,max(0.0,-dot(N,V))+.02)); else if(dot(N,G)<.35) N=G;
  float det=dux.x*duy.y-dux.y*duy.x; vec3 Pu=vec3(0),Pv=vec3(0); if(abs(det)>1e-14){ Pu=(dwx*duy.y-dwy*dux.y)/det; Pv=(dwy*dux.x-dwx*duy.x)/det; }
  dux*=u_crisp; duy*=u_crisp; dwx*=u_crisp; dwy*=u_crisp; float lu=length(Pu),lv=length(Pv); bool frame=lu>1e-5&&lv>1e-5; vec2 uv=i.uv; float lod=0.0, shade=1.0;
  vec3 T=vec3(1,0,0),B=vec3(0,1,0); if(frame){ vec3 tu=Pu-N*dot(N,Pu), tv=Pv-N*dot(N,Pv); if(dot(tu,tu)>1e-12&&dot(tv,tv)>1e-12){ T=normalize(tu); B=normalize(tv); } else frame=false; }
  vec4 mapN=vec4(.5,.5,1,1), mapM=vec4(.7,0,0,0); float gain=1.0, raw=1.0, ink=1.0, near_=1.0; vec4 A=U;
  if((u_has&2)!=0&&frame){
    vec2 s=vec2(textureSize(u_nrm,0)); lod=max(0.0,.5*log2(max(dot(dux*s,dux*s),dot(duy*s,duy*s))+1e-8));
    if(u_relief>.05&&lod<4.0){                                                /* march into the height map */
      float depth=u_relief*(u_body!=0?1.0:1.5)*(lu/u_texels.x), fade=1.0-smoothstep(2.0,4.0,lod); if(u_body==0&&u_near==5&&N.y>.8) depth=min(depth,.020);      /* the carved floors of the pen and the cage: a texel and a half was 7 cm there, every ridge hid the groove behind it, and with it the carving */ vec3 d=-V; float dn=max(dot(V,N),.24); vec2 st=vec2(dot(d,Pu)/(lu*lu),dot(d,Pv)/(lv*lv))/dn*depth*fade;
      int n=int(mix(28.0,10.0,sat(dot(V,N)))*(u_body!=0?1.0:1.3)); float h=1.0,ph=1.0,step=1.0/float(n); vec2 q=uv,pq=uv; float l=max(lod-.5,0.0);
      if(u_near<1&&u_body==0&&u_kind==0&&N.y>.7) st*=min(1.0,.030/depth);      /* the stone floors: a texel is three centimetres wide there, joints were cut as deep as a hand and the stone turned to dough */
      float hh=textureLod(u_nrm,q,l).b,pp=hh; for(int k=0;k<n&&hh<h;k++){ pq=q; ph=h; pp=hh; h-=step; q+=st*step; hh=textureLod(u_nrm,u_body!=0?q:1.0-abs(1.0-abs(q)),l).b; }
      float a=ph-pp,b=hh-h; float t=a+b>1e-5?a/(a+b):0.0; uv=mix(pq,q,t); if(u_body==0){ if(uv.x<0.0||uv.x>1.0) T=-T; if(uv.y<0.0||uv.y>1.0) B=-B; uv=1.0-abs(1.0-abs(uv)); } vec2 m=.5/s; uv=clamp(uv,m,1.0-m);      /* past the picture's edge it goes on mirrored: held at the edge it drew bar codes */
      float at=textureLod(u_nrm,uv,l).b, occ=0.0; vec2 up=-st*.5; for(int k=1;k<=4;k++) occ=max(occ,(textureLod(u_nrm,uv+up*float(k)*.12*vec2(1,1),l).b-at)-float(k)*.12); shade=1.0-(u_body!=0?.45:.70)*sat(occ*3.0)*fade; }
    mapN=textureGrad(u_nrm,uv,dux,duy); mapM=textureGrad(u_mat,uv,dux,duy); gain=max(textureGrad(u_gain,uv,dux,duy).r*(255.0/128.0),.5); }
  bool bare=(u_has&4)!=0; if(bare){ A=vec4(textureGrad(u_bare,uv,dux,duy).rgb,1.0); gain=1.0; if(u_body==0){ vec2 s=vec2(textureSize(u_bare,0)); float l=max(.5*log2(max(dot(dux*s,dux*s),dot(duy*s,duy*s))+1e-8),0.0); float up_=1.0-.7*sat(N.y); vec3 m=textureLod(u_bare,uv,l+2.2).rgb; A.rgb=m+(A.rgb-m)*mix(1.20,.80,up_*smoothstep(.2,1.6,l)); } }      /* far off, small specks are noise */
  else if((u_has&1)!=0){ A=textureGrad(u_alb,uv,dux,duy); raw=lum(toLin(A.rgb)); if(u_body==0) near_=max(lum(toLin(textureLod(u_alb,uv,lod+3.2).rgb)),lum(toLin(textureLod(u_alb,uv,lod+5.0).rgb))*.7); if(u_body==0) A.rgb=toEnc(max(toLin(A.rgb)*(painted?.3:1.0)*(u_kind==0?mix(unlit(u_alb,uv,u_lift.z),1.0,sat(mapM.a*2.0)):1.0),vec3(.010/u_lift.x))); }
  if((u_has&2)!=0&&frame){ vec2 a=mapN.xy-textureLod(u_nrm,uv,lod+1.6).xy; mapM.r=min(sqrt(sqrt(pow(mapM.r,4.0)+min(dot(a,a)*7.0,.35)*sat(lod+.6))),1.0); }
  if((u_has&2)!=0&&frame&&u_body==0){ vec2 s1=textureLod(u_nrm,uv,lod+2.0).xy,s2=textureLod(u_nrm,uv,lod+4.0).xy; vec2 fine_=mapN.xy-s1, mid_=s1-s2; mapN.xy=s2*1.15-.075+mid_*1.25+fine_*.70*(1.0-.5*smoothstep(.0,2.0,lod)); mapM.r=min(1.0,mapM.r+min(length(fine_)*.55,.22)); }
  if(u_body!=0){ float k=smoothstep(.12,.36,maxc(A.rgb)); mapN.xy=.5+(mapN.xy-.5)*mix(.18,1.0,k); mapM.r=max(mapM.r,mix(.52,0.0,k)); }      /* the relief was read from the paint, however faint: a plain black robe turned into ribbed rubber */ vec3 nt=vec3(mapN.xy*2.0-1.0,0); nt.z=sqrt(max(.05,1.0-dot(nt.xy,nt.xy))); vec3 nd=N;
  float skin=mapM.b, rough=mapM.r, metal=mapM.g, emit=mapM.a;
  if(bare&&frame){ vec2 s=vec2(textureSize(u_bare,0)); float lb=.5*log2(max(dot(dux*s,dux*s),dot(duy*s,duy*s))+1e-8), near=1.0-smoothstep(.4,1.7,lb);      /* the finished picture is finer than the maps: its own grain bends the light too */
    if(near>.01){ vec2 e=1.1/s; float l=max(lb,0.0); vec4 q=vec4(lum(textureLod(u_bare,uv+vec2(e.x,0),l).rgb),lum(textureLod(u_bare,uv-vec2(e.x,0),l).rgb),lum(textureLod(u_bare,uv+vec2(0,e.y),l).rgb),lum(textureLod(u_bare,uv-vec2(0,e.y),l).rgb));
      nt.xy+=clamp(vec2(q.y-q.x,q.z-q.w)/max(dot(q,vec4(.25)),.08)*.55,-.38,.38)*near; } }
  if(frame&&(u_has&2)!=0){
    if(u_body!=0&&u_near>=0){                                                 /* skin, leather, cloth, steel or raw meat: finer than the maps */
      int L=u_near!=99?u_near:metal>.5?4:skin>.45?10:rough>.66?12:11; vec2 s=u_texels*.0085*(L==10||L==12?.55:1.0); vec3 c=grain(uv*s,dux*s,duy*s,L); float k=L==4?.45:L==12?.65:.85;
      nt.xy+=c.gb*k*.85; rough=clamp(rough-c.r*.22,.07,1.0); A.rgb*=pow(max(1.0+c.r*(L==10?.46:.82),.05),1.0/2.2); }
    else if(u_body!=0){ vec2 q=uv*u_texels; float near=1.0-smoothstep(1.0,3.0,lod);                       /* the same, made of noise where the art is missing */
      if(near>.01){ float e=.35; vec2 f=q*mix(5.0,7.0,skin); float a=n2(f),dx=n2(f+vec2(e,0))-a,dy=n2(f+vec2(0,e))-a; float cloth=sat((rough-.62)*5.0)*(1.0-skin); vec2 w=sin(q*18.85)*cloth*.16; nt.xy+=(vec2(-dx,dy)*mix(.30,.42,skin)*(1.0-metal)+w)*near; rough=clamp(rough+(a-.5)*.14*near,.08,1.0); } }
    nd=normalize(T*nt.x-B*nt.y+N*nt.z);
    if(u_body==0&&u_near>=0&&u_kind==0){                                      /* walls and floors: laid out in the world, so that it runs on across the pictures */
      vec3 w=i.w+Pu*(uv.x-i.uv.x)+Pv*(uv.y-i.uv.y),t=vec3(1,0,0),b=vec3(0,0,-1); if(abs(N.y)<.7){ float a=floor(atan(N.z,N.x)*2.5465+.5)*.3927; t=vec3(-sin(a),0,cos(a)); b=vec3(0,1,0); }
      vec3 c=grain(vec2(dot(w,t),-dot(w,b)),vec2(dot(dwx,t),-dot(dwx,b)),vec2(dot(dwy,t),-dot(dwy,b)),u_near); float k=(u_has&4)!=0?1.0:.6; if(u_near==4||u_near==9||u_near==6) k*=.7;
      nd=normalize(nd+(t*c.g+b*c.b)*k*.80); rough=clamp(rough-c.r*.26*k,.05,1.0); A.rgb*=pow(max(1.0+c.r*.74*k,.05),1.0/2.2); }
    if(dot(nd,V)<.03) nd=normalize(nd+V*(.03-dot(nd,V)+.02)); }
  vec3 alb=src; vec4 glow=vec4(0); float ao=(u_body==0&&u_near==7?mix(1.0,mapN.a,.45):mapN.a)*shade, match=0.0; if(u_body==0&&u_kind==0){ float k=smoothstep(.0003,.0060,max(raw,near_*.7)); ink=mix(.45,1.0,k); ao*=mix(.55,1.0,k); rough=mix(.82,rough,k); metal*=k; nd=normalize(mix(N,nd,k)); }      /* black paint is a place no light reaches, and says nothing about its surface */
  if((u_has&1)!=0){
    vec3 want=due;
    want*=u_show; vec3 more=src-want;
    /* Fire, sparks and lightning were added on top of the finished picture. What is brighter in every colour is light in front of the surface, not paint. */
    float front_=burns?1.0:own&&u_kind==0?smoothstep(.05,.15,maxc(more))*smoothstep(-.10,-.04,min(more.r,min(more.g,more.b))):0.0; vec3 clip_=smoothstep(.86,.99,src)*smoothstep(.04,.14,more);
    { vec3 as=want*(maxc(src)/max(maxc(want),.02)); bool can=all(lessThanEqual(src,min(U.rgb*2.0*u_show,1.0)+.07)); if(can&&!burns) front_*=smoothstep(.10,.26,maxc(abs(src-as))/max(maxc(src),.05)); }      /* the same paint, only brighter, is a lit corner of 1998: lamps do that here */ glow=burns?vec4(0,0,0,1):vec4(mix(max(more,0.0),src,clip_)*front_,own?1.0:0.0);      /* a torch's painted fire goes: real gas burns there */      /* a clipped channel hides how much was added */
    float same=0.0; if(u_body!=0){ vec3 most=min(max(U.rgb,textureLod(u_alb,i.uv,fine+2.0).rgb*1.25)*2.0*u_show,1.0); same=(1.0-smoothstep(.06,.22,maxc(src-most)))*(1.0-u_alight); front_*=1.0-same; glow.rgb*=1.0-same; }      /* the console lights a fighter's paint up to twice as bright, and does when a shock flashes: only what is past that is light in front */
    if(u_body==0&&!burns){ float fiery=smoothstep(.04,.12,more.r)*smoothstep(.03,.10,more.r-more.b)*smoothstep(-.02,.04,more.r-more.g); front_=max(front_,fiery); glow=max(glow,vec4(max(more,0.0)*fiery,fiery)); }      /* red and yellow added to a wall is fire in front of it, down to its last wisp */
    bool ink_=u_nhud>0&&letters(suv); if(ink_){ front_=1.0; glow=vec4(max(more,0.0),1.0); } else if(u_ownfx!=0) glow.rgb=vec3(0);      /* its fire and sparks are drawn by tk_light_effects.inc: what is left is the coloured light a kill move of 1998 throws on the walls */
    if(front_>.3&&!burns&&!ink_&&u_ownfx==0&&(px.x&7)==3&&(px.y&7)==3){ uint w=uint(clamp(lum(glow.rgb),0.0,1.0)*15.0+.5); vec3 q=clamp(i.w+16.0,0.0,32.0)*32.0; atomicAdd(f_w,w); atomicAdd(f_x,uint(q.x)*w); atomicAdd(f_y,uint(q.y)*w); atomicAdd(f_z,uint(q.z)*w); atomicAdd(f_area,uint(float(w)*min(z*z,100.0)*4.0)); vec3 l=toLin(glow.rgb)*255.0; atomicAdd(f_r,uint(l.r)); atomicAdd(f_g,uint(l.g)); atomicAdd(f_b,uint(l.b)); }
    vec3 e=abs(src-want); float d=maxc(e)/(.10+max(maxc(src),maxc(want))*.8); match=ink_?1.0:own?max(max(1.0-smoothstep(.16,.42,d),same),min(front_*1.6,1.0)):1.0;
    if(own&&u_body==0&&u_kind==0&&!ink_&&match<.9&&lum(src)>lum(want)+.08){ float seam=0.0,r_=max(2.5*u_px.y/1080.0,2.0); for(int a=0;a<4;a++){ ivec2 v=ivec2(round(vec2(a==0?1.0:a==1?-1.0:0.0,a==2?1.0:a==3?-1.0:0.0)*r_)); vec3 n_=texelFetch(u_scene,clamp(px+v,ivec2(0),ivec2(u_px)-1),0).rgb; seam=max(seam,1.0-smoothstep(.16,.42,maxc(abs(n_-want))/(.10+max(maxc(n_),maxc(want))*.8))); }
      match=max(match,seam); front_*=1.0-seam; glow.rgb*=1.0-seam; }      /* a pixel or two of the next wall's white paint, where the console's edge lies beside ours, is no light: two steps on the picture shows our own paint */
    if(own&&u_fires>0&&u_body==0&&maxc(src)>.42&&behind(i.w)) match=1.0;      /* the wall as the painted fire bleached it */
    vec3 mine=toEnc(toLin(min(A.rgb*unpaint(i.c,u_baked),1.0))*mix(gain,1.0,u_baked)); vec3 is=toEnc(min(toLin(src)/max(pow(u_show,2.2),.02),1.0));      /* the fade to black comes last, in the film */
    if(own&&u_kind==0&&maxc(more)<.045){ vec3 t=clamp(toLin(src)/max(toLin(want),vec3(1e-3)),0.0,1.0); float hue=(maxc(t)-min(t.r,min(t.g,t.b)))/max(maxc(t),1e-3), blob=(1.0-smoothstep(.12,.34,hue))*(u_body!=0?1.0:smoothstep(.6,.85,N.y)); is=mix(toEnc(toLin(mine)*t),mine,blob);
      if(u_body==0&&maxc(t)<.92&&N.y<.85){ float kill=0.0; for(int k=0;k<lamps.length();k++) if(abs(lamps[k].d.w-.88)<.001&&abs(lamps[k].k.x-.985)<.001) kill=(1.0-smoothstep(.6,.85,N.y))*(1.0-smoothstep(.30,.60,hue)); emit*=mix(1.0,maxc(t),kill); match=max(match,kill); } }      /* a kill move: the console turns its set down by darkening the paint. On a wall that is light, and our own lamps go down by themselves: counted twice, it made the rooms black. A stain keeps its hue */      /* darker: a stain or smoke keeps its hue, the round blob under a fighter goes, real shadows are here */
    if(own&&u_body==0&&u_kind==0&&!ink_){ float s=(src.r+src.g)/max(want.r+want.g,.02),b=want.b*s,q=src.b/max(b,.01),lit=(1.0-smoothstep(.72,.92,s))*smoothstep(1.25,1.60,q)*smoothstep(.03,.07,src.b-b)*(1.0-smoothstep(.03,.08,max(abs(src.r-want.r*s),abs(src.g-want.g*s))));
      mine=toEnc(toLin(mine)*mix(vec3(1),vec3(.80,.95,1.30)*mix(.80,mix(.28,.50,smoothstep(1.7,2.9,q)),smoothstep(.6,.85,N.y)),lit)); match=mix(match,1.0,lit); }      /* a kill move of 1998 turns the set down to .6 and throws a round blue light on it: that is light, not paint. A breath of the cold stays */      /* another literal: the compiler takes 16000 characters in one )" R"( */
    alb=mix(is,mine,match);
    float over=lum(src)-lum(want); emit=mix(smoothstep(.12,.45,over)*smoothstep(.55,.92,max(maxc(src)-.35*min(src.r,min(src.g,src.b)),lum(src)-.1)),emit,match); if(match<.5){ metal*=match*2.0; } }
  if(u_body==0&&u_kind==0&&emit<.3){ float h=(u_has&2)!=0?mapN.b-textureLod(u_nrm,uv,lod+4.5).b:0.0; vec3 c=toLin(alb); age(i.w,N,h,u_wetfloor,c,nd,rough,metal,ao); alb=toEnc(c); }
  if(u_kind==-12) alb=gl_FrontFacing?vec3(0,1,0):vec3(1,0,0);
  /* a third literal, for the same reason )" R"( */
  if(u_fires>0&&bare&&(u_has&1)!=0&&u_kind==0&&u_body==0&&N.y>.7){ vec2 s=vec2(textureSize(u_alb,0)); float top=log2(min(s.x,s.y)),all_=max(lum(toLin(textureLod(u_alb,i.uv,12.0).rgb)),1e-4),most=0.0;
    for(int k=0;k<4;k++) most=max(most,lum(toLin(textureLod(u_alb,vec2(k&1,k>>1)*.875+.0625,max(top-3.0,0.0)).rgb)));
    if(most>all_*.5){ float l=max(.5*log2(max(dot(dux*s,dux*s),dot(duy*s,duy*s))+1e-8),0.0), a=lum(toLin(textureLod(u_alb,uv,l).rgb)), b=lum(toLin(textureLod(u_alb,uv,max(l+1.0,top-3.3)).rgb)), k=smoothstep(.02,.40,lum(toLin(textureLod(u_alb,uv,max(top-4.0,0.0)).rgb))/all_), e=all_*.12;
      ink*=mix(.04,1.0,k)*clamp(pow((a+e)/(b+e),.70),.60,1.75); rough=mix(.95,rough,k); metal*=k; } }      /* the floor of the Ruins, a quarter to a picture: its rings and arrows were its brightest paint, and past the outer ring it broke off into black. The finished stone runs on into the corners and has the rings darker than the rest */
  if(u_kind==1&&u_body==0){ vec2 w=i.w.xz*2.1; float t=u_time*.55; vec2 g=vec2(noise3(vec3(w+vec2(.09,0),t))-noise3(vec3(w-vec2(.09,0),t)),noise3(vec3(w+vec2(0,.09),t))-noise3(vec3(w-vec2(0,.09),t)))+.5*vec2(noise3(vec3(w*2.7+4.0,t*1.6))-noise3(vec3(w*2.7+vec2(4.2,4.0),t*1.6)),noise3(vec3(w*2.7+9.0,t*1.6))-noise3(vec3(w*2.7+vec2(9.0,9.2),t*1.6))); nd=normalize(N-T*g.x*.55-B*g.y*.55); rough=.045; metal=0.0; ao=1.0; }
  if(u_kind==2) emit*=.75+.6*noise3(vec3(i.w.xz*1.3,u_time*.35));
  if(u_fires>0&&bare&&(u_has&1)!=0&&u_kind==0&&u_body==0&&emit<=0.0){ vec3 c=toLin(textureLod(u_alb,i.uv,12.0).rgb); float f=smoothstep(.90,.97,(c.r-c.b)/max(c.r,1e-4))*smoothstep(.005,.015,c.r);
    if(f>0.0){ vec2 s=vec2(textureSize(u_alb,0)); c=toLin(textureLod(u_alb,i.uv,max(log2(min(s.x,s.y))-3.0,0.0)).rgb); f*=smoothstep(.70,.95,(c.r-c.b)/max(c.r,1e-4))*sqrt(sat(c.r*9.0));
      if(f>.003){ c=toLin(alb); alb=toEnc(mix(c,min(lum(c)*vec3(2.0,1.08,.05),1.0),sat(f*2.0))); ink*=mix(.10,1.0,sat(f*3.0)); emit=max(f*(.285+.09*noise3(vec3(i.w.xz*1.7,i.w.y*1.5-u_time*2.3))),.001); } } }      /* the slits of the Ruins: the stone behind each fire was painted gold from its foot to the roof. No lamp a hand's breadth before it can do that, so it glows by itself */
  /* Keep the painted grain on dry cloth and skin in both reflection rays and direct light.
     The separate liquid coat and metal fittings can still catch a sharp highlight. */
  if(u_body!=0){
    rough=max(rough,mix(mix(.74,.66,skin),.42,metal));
    ao*=mix(.82,1.0,sat(ao));
  }
  float ink0=ink; o_n=vec4(octE(nd),octE(N)); if(u_body==0&&emit<=0.0) ink*=smoothstep(0.0,.90,maxc(i.c));      /* the game lets the set end in the dark */
  if(bare&&(u_has&1)!=0&&u_body==0&&u_kind==0&&emit<=0.0){ vec2 s=vec2(textureSize(u_alb,0)); vec2 b8=min(i.uv,1.0-i.uv)*s/min(s.x,s.y)*8.0; float was=lum(toLin(textureLod(u_alb,i.uv,max(log2(min(s.x,s.y))-4.0+smoothstep(.5,1.5,min(b8.x,b8.y)),0.0)).rgb)),      /* eight cells across the picture, sixteen at its edge: there the dark is no wider than a cell, and a wide one stayed half lit up to the last row */ all_=lum(toLin(textureLod(u_alb,i.uv,12.0).rgb)); if(u_near==7){ float fall=mix(.03,1.0,N.y>.8?pow(sat(was/.12),.6):sqrt(sat(was/.045))),e=smoothstep(.0,.20,fall); ink*=e; alb=toEnc(toLin(alb)*(fall/e)); } else ink*=smoothstep(.03,.60,was/max(all_,1e-4)); 
    if(u_near==5&&N.y>.8){ float l=max(.5*log2(max(dot(dux*s,dux*s),dot(duy*s,duy*s))+1e-8),0.0), a=lum(toLin(textureLod(u_alb,uv,l).rgb)), b=lum(toLin(textureLod(u_alb,uv,max(l+1.0,log2(min(s.x,s.y))-3.3)).rgb)), e=all_*.12; alb*=clamp(pow((a+e)/(b+e),.32),.76,1.27); }      /* and the lines it drew on those two floors, ring, horns, lips: lighter and darker than the stone beside them */
  }      /* and paints that dark into the picture, too: the finished surface has lost it */
  if(bare&&(u_has&1)!=0&&u_body==0&&u_kind==0&&u_near!=5&&emit<=0.0){ vec2 s=vec2(textureSize(u_alb,0)); vec3 old=toLin(textureLod(u_alb,i.uv,max(log2(min(s.x,s.y))-5.0,0.0)).rgb); float ol=max(lum(old),1e-4); vec3 hue=1.0+(clamp(old/ol,.30,2.0)-1.0)*.75*smoothstep(.0006,.0060,ol)*match*(abs(N.y)<.5?smoothstep(.22,.34,mapM.r):1.0); alb=toEnc(toLin(alb)*hue/(1.0+(max(maxc(hue),1.0)-1.0)*.75)); }      /* moss, rust and old blood of 1998, as broad stains: the finished surface came out grey. A looking-glass stays what it is, and so does rust: redder, the film takes it for blood */
  alb=toLin(alb)*ink; o_a=vec4(toEnc(u_body!=0?lift(alb,1.35,1.0):bare?alb:stone(alb,mix(mix(1.0+(u_lift.x-1.0)*.30,u_lift.x,u_kind==0?smoothstep(.0008,.0070,near_):1.0),2.3,sat(emit*2.0)))),ao); o_m=vec4(rough,metal,skin*match,emit);
  vec4 pc=u_pvp*vec4(i.q,1); vec2 pu=pc.xy/max(pc.w,.05)*.5+.5; o_v=vec4(suv-pu,pc.w,u_body!=0?2.0+u_mark:burns?.9:ink<ink0?mix(.55,.85,smoothstep(0.0,.70,ink/ink0)):1.0); o_z=z;      /* .55 .. .85: the set ends here */ o_g=glow; }
#endif
)";
/* Along outlines nobody can tell light from paint: take it from the nearest place that can. */
static const char k_shine_fs[] = R"(
out vec4 o; uniform sampler2D u_g,u_z;
void main(){ ivec2 p=ivec2(gl_FragCoord.xy),top=ivec2(u_px)-1; vec4 c=texelFetch(u_g,p,0); if(c.a<.5){ vec3 s=vec3(0); float z=texelFetch(u_z,p,0).r; float w=0.0,k=max(u_px.y/1080.0,.7); for(int r=1;r<5&&w<2.5;r++) for(int i=0;i<8;i++){ float a=float(i)*.7854+float(r)*.4; ivec2 q=clamp(p+ivec2(round(vec2(cos(a),sin(a))*float(r)*1.7*k)),ivec2(0),top); vec4 t=texelFetch(u_g,q,0); if(t.a>.5&&abs(texelFetch(u_z,q,0).r-z)<.10+.03*z){ s+=t.rgb; w+=1.0; } } c.rgb=w>0.0?s/w:vec3(0); }
  o=vec4(toLin(c.rgb),1); })";
/* What the console drew: view depth, 0 nothing, -1 letters and bars (flat, on top). */
static const char k_prep_fs[] = R"(
out vec4 o; uniform sampler2D u_depth,u_mask,u_scene; uniform int u_marks,u_lava;
bool melt(vec3 c){ return abs(c.g-c.b)<.022&&(c.r<.055||(c.g>c.r*.17&&c.g<c.r*.31)); }
bool flat2(ivec2 q){ return texelFetch(u_mask,q,0).r<.5&&(texelFetch(u_depth,q,0).r>.5||maxc(texelFetch(u_scene,q,0).rgb)>.02); }
/* A hair with nothing on both sides, below the bars, is the rim of a wall and no letter: the HD pictures run round there, bright paint from their other end mixes in. */
bool none(ivec2 q){ q=clamp(q,ivec2(0),ivec2(u_px)-1); return texelFetch(u_depth,q,0).r==0.0&&maxc(texelFetch(u_scene,q,0).rgb)<=.02; }
bool hair(ivec2 p){ if(float(p.y)>u_px.y*.82||u_nhud>0&&letters((vec2(p)+.5)/u_px)) return false; int r=int(round(max(3.0*u_px.y/1080.0,2.0))); for(int d=0;d<4;d++){ ivec2 e=(d==0?ivec2(1,0):d==1?ivec2(0,1):d==2?ivec2(1,1):ivec2(1,-1))*r; if(none(p+e)&&none(p-e)) return true; } return false; }
void main(){ ivec2 p=ivec2(gl_FragCoord.xy),e=ivec2(u_px)-1; float d=texelFetch(u_depth,p,0).r; vec2 to_; if(d<0.0) d=-1.0; else if(u_marks!=0&&flat2(p)&&(u_sticks==0||stick(vec2(p)+.5,to_)<0||u_nhud>0&&letters((vec2(p)+.5)/u_px))){
  int n=0; for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) n+=int(flat2(clamp(p+ivec2(x,y),ivec2(0),e)));
  if(n>3){ int more=0; bool lit=maxc(texelFetch(u_scene,p,0).rgb)>.14; for(int i=0;i<16&&!lit;i++){ float a=float(i)*.3927; ivec2 q=clamp(p+ivec2(vec2(cos(a),sin(a))*(i%2==0?1.2:2.7)*u_px.y/270.0),ivec2(0),e); if(flat2(q)){ more++; lit=maxc(texelFetch(u_scene,q,0).rgb)>.14; } }
    if((lit||more>9)&&!hair(p)) d=-1.0; } }                          /* a lone line or a dark speck is an edge, not a letter */
  if(u_lava!=0&&d<0.0&&(float(p.y)+.5)/u_px.y<.62){ bool m=melt(texelFetch(u_scene,p,0).rgb); for(int i=0;i<16&&!m;i++){ float a=float(i)*.7854+float(i/8)*.39; vec3 c=texelFetch(u_scene,clamp(p+ivec2(round(vec2(cos(a),sin(a))*(i<8?1.0:2.2)*max(u_px.y/900.0,1.0))),ivec2(0),e),0).rgb; m=c.r>.055&&melt(c); } if(m) d=0.0; }      /* the card of melt, and its smoothed rim */
  o=vec4(d); })";
/* The world is drawn smaller than the window, each time shifted by a part of a pixel. What the console drew is picked up at the very same spots. */
static const char k_inner_fs[] = R"(
layout(location=0) out vec4 o_c; layout(location=1) out float o_z; uniform sampler2D u_scene,u_whole;
void main(){ vec2 k=vec2(textureSize(u_whole,0)); ivec2 p=clamp(ivec2((gl_FragCoord.xy/u_px-u_jit)*k),ivec2(0),ivec2(k)-1); o_c=texelFetch(u_scene,p,0); o_z=texelFetch(u_whole,p,0).r; })";
/* One level of the small copy the rays read. */
static const char k_layer_fs[] = R"(
in vec2 v_uv; out vec4 o; uniform sampler2D u_alb,u_mat,u_gain; uniform int u_pass,u_maps; uniform float u_lod,u_mean;      /* alpha: 1 a finished surface, .8 paint that still wants stone(), 0 an opening */
void main(){ if(u_pass==0){ vec4 a=textureLod(u_alb,v_uv,u_lod); if(u_maps>1){ o=vec4(a.rgb,sat((textureLod(u_gain,v_uv,u_lod).r-.12)*20.0+.5)); return; } float q=u_maps!=0?textureLod(u_gain,v_uv,u_lod).r:.5; vec3 c=toLin(a.rgb)*max(q*(255.0/128.0),.5); if(u_mean>0.0) c*=unlit(u_alb,v_uv,u_mean); if(u_maps!=0) c=max(mix(c*.3,c,sat(a.a)),vec3(.0010)); o=vec4(toEnc(c),(u_maps!=0?sat((q-.12)*20.0+.5):a.a)*.8); } else o=u_maps!=0?textureLod(u_mat,v_uv,u_lod):vec4(.7,0,0,0); })";
static const char k_full_vs[] = R"(#version 430 core
out vec2 v_uv; void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,1,1); })";
/* What has no model (debris, weapons, sparks) takes its shape from the console's depth; the
 * cracks between console polygons take their neighbour's surface. First decide, then write. */
static const char k_find_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(r32i,binding=0) uniform iimage2D i_do; uniform sampler2D u_depth,u_z,u_scene; uniform int u_shut;      /* 1: a closed room, nothing is seen past its walls */
float Z(ivec2 p){ return texelFetch(u_z,clamp(p,ivec2(0),ivec2(u_px)-1),0).r; }
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_px)))) return; float g=texelFetch(u_z,p,0).r, s=texelFetch(u_depth,p,0).r; int o=0,was=imageLoad(i_do,p).r; if(was==0x7fffffff) was=0; float k=u_px.y/1080.0; ivec2 side=ivec2(0);
  if(was>0&&s>.5&&abs(float(was)/800.0-s/512.0)<.04+.012*s/512.0){ imageStore(i_do,p,ivec4(0)); return; } if(was>0&&s<=.5&&g<=0.0){ imageStore(i_do,p,ivec4(0)); return; } if(was<0) s=0.0;      /* a fighter: rounder now than the console drew him */
  if(s>.5&&g>s/512.0+.03&&u_fires>0&&flame(wp((vec2(p)+.5)/u_px,s/512.0),texelFetch(u_scene,p,0).rgb)) s=0.0;
  if(s>.5){ s/=512.0; float tol=.035+.009*s; if(g<=0.0||s<g-tol){ o=1; for(int a=0;a<16&&o==1;a++){ float t=float(a%8)*.7854,r=(a<8?1.2:2.4)*max(k,.8); ivec2 v=ivec2(round(vec2(cos(t),sin(t))*r)); float q=Z(p+v); if(q>0.0&&abs(q-s)<tol*1.5){ o=g<=0.0?2:0; side=v; } }
    if(o==1){ int m=0; for(int a=0;a<8;a++){ float t=float(a)*.7854; m+=int(abs(texelFetch(u_depth,clamp(p+ivec2(round(vec2(cos(t),sin(t)))),ivec2(0),ivec2(u_px)-1),0).r/512.0-s)<tol); } if(m<3) o=0; }
    if(o==1){ int m=0; float b=maxc(texelFetch(u_scene,p,0).rgb); for(int a=0;a<16&&b<.055;a++){ float t=float(a)*.7854; ivec2 q=clamp(p+ivec2(round(vec2(cos(t),sin(t))*(a<8?3.0:6.0)*k)),ivec2(0),ivec2(u_px)-1); b=max(b,maxc(texelFetch(u_scene,q,0).rgb)); float e=texelFetch(u_depth,q,0).r,f=Z(q); m+=int(e>.5&&(f<=0.0||e/512.0<f-tol)); } if(b<.055&&m<9) o=0; } } }      /* a lone mark is no thing, only the ragged edge of one; nor are loose black specks on black */
  else if(g<=0.0&&s>-.5){ o=2; float c=maxc(texelFetch(u_scene,p,0).rgb); if(c>.05) for(int a=0;a<8&&side==ivec2(0);a++){ float t=float(a)*.7854; ivec2 v=ivec2(round(vec2(cos(t),sin(t))*ceil(3.0*k))),q=clamp(p-v,ivec2(0),ivec2(u_px)-1);
      if(Z(p+v)>0.0&&Z(q)<=0.0&&texelFetch(u_depth,q,0).r==0.0&&c>.05+max(maxc(texelFetch(u_scene,q,0).rgb),maxc(texelFetch(u_scene,clamp(p+v,ivec2(0),ivec2(u_px)-1),0).rgb))) side=v; } }      /* the same hair a pixel past the end of our wall: the wall goes on */
  if(o==2){ o=0; int R=int(ceil((u_shut!=0?22.0:9.0)*k)); for(int d=0;d<4&&o==0;d++){ ivec2 e=d==0?ivec2(1,0):d==1?ivec2(0,1):d==2?ivec2(1,1):ivec2(1,-1); int a=0,b=0; float za=0.0,zb=0.0;
      for(int i=1;i<=R&&(a==0||b==0);i++){ if(a==0){ za=Z(p+e*i); if(za>0.0) a=i; } if(b==0){ zb=Z(p-e*i); if(zb>0.0) b=i; } }
      if(a>0&&b>0&&a+b<=R+1&&abs(za-zb)<.35+.08*min(za,zb)){ ivec2 v=a<=b?e*a:-e*b; o=2+(v.x+64)+(v.y+64)*128; } }
    if(o==0&&s<.5){ int all_=0; float near=1e9; ivec2 best=ivec2(0); for(int d=0;d<4&&all_==d;d++){ vec2 e=d==0?vec2(1,0):d==1?vec2(0,1):d==2?vec2(.7071,.7071):vec2(.7071,-.7071); float a=0.0,b=0.0,za=0.0,zb=0.0;
      for(float i=2.0;i<=20.0&&(a==0.0||b==0.0);i+=max(1.0,i*.25)){ if(a==0.0&&(za=Z(p+ivec2(e*i*k)))>0.0) a=i; if(b==0.0&&(zb=Z(p-ivec2(e*i*k)))>0.0) b=i; }
      if(a==0.0||b==0.0||abs(za-zb)>.35+.08*min(za,zb)||Z(p+ivec2(e*(a+5.0)*k))<=0.0||Z(p-ivec2(e*(b+5.0)*k))<=0.0||Z(p+ivec2(e*(a+9.0)*k))<=0.0||Z(p-ivec2(e*(b+9.0)*k))<=0.0) break; all_++; if(min(a,b)<near){ near=min(a,b); best=ivec2(e*(a<b?a+1.5:-b-1.5)*k); } }
      if(all_==4&&all(lessThan(abs(best),ivec2(63)))) o=2+(best.x+64)+(best.y+64)*128; } }
  if(o==0&&side!=ivec2(0)) o=2+(side.x+64)+(side.y+64)*128;      /* the edge of the set as the console drew it, a pixel past ours: the same wall goes on */
  imageStore(i_do,p,ivec4(o)); })";
static const char k_mend_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba16,binding=0) uniform image2D i_n; layout(rgba8,binding=1) uniform image2D i_a; layout(rgba8,binding=2) uniform image2D i_m; layout(rgba16f,binding=3) uniform image2D i_v; layout(r32f,binding=4) uniform image2D i_z;
uniform isampler2D u_do; uniform sampler2D u_scene,u_depth; uniform float u_show;
float Z(ivec2 p){ return texelFetch(u_depth,clamp(p,ivec2(0),ivec2(u_px)-1),0).r/512.0; }
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_px)))) return; int k=texelFetch(u_do,p,0).r; if(k==0) return;
  if(k>1){ k-=2; ivec2 q=clamp(p+ivec2(k%128-64,k/128-64),ivec2(0),ivec2(u_px)-1);
    /* Never read a neighbour another invocation may be replacing in this dispatch. */
    if(texelFetch(u_do,q,0).r!=0) return;
    imageStore(i_n,p,imageLoad(i_n,q)); vec4 a=imageLoad(i_a,q),v=imageLoad(i_v,q); float gap=Z(p)>0.0?0.0:smoothstep(2.0,6.0,length(vec2(q-p))*1080.0/u_px.y); if(gap>0.0&&v.w<1.1) v.w=min(v.w,mix(.85,.55,gap));      /* a crack takes the wall beside it; a gap the console left black stays a black joint: one row of texels drawn out over ten pixels is a stack of bars */
    imageStore(i_a,p,vec4(a.rgb*mix(.8,0.0,gap),a.a*.6)); imageStore(i_m,p,imageLoad(i_m,q)); imageStore(i_v,p,v); imageStore(i_z,p,imageLoad(i_z,q)); return; }
  float z=Z(p); vec2 uv=(vec2(p)+.5)/u_px; vec3 P=wp(uv,z); vec2 e=1.0/u_px; const int r=2; float l=Z(p-ivec2(r,0)),R=Z(p+ivec2(r,0)),d=Z(p-ivec2(0,r)),u=Z(p+ivec2(0,r));
  vec3 dx=abs(l-z)<abs(R-z)&&l>0.0||R<=0.0?P-wp(uv-vec2(r*e.x,0),l):wp(uv+vec2(r*e.x,0),R)-P, dy=abs(d-z)<abs(u-z)&&d>0.0||u<=0.0?P-wp(uv-vec2(0,r*e.y),d):wp(uv+vec2(0,r*e.y),u)-P;
  vec3 V=normalize(u_eye-P), n=normalize(cross(dx,dy)+1e-9); if(dot(n,V)<0.0) n=-n; if(dot(n,n)<.5||any(isnan(n))) n=V;
  ivec2 from=p; if(u_sticks>0){ vec2 to; int i=stick(vec2(p)+.5,to); if(i>=0) from=beside(vec2(p)+.5,i,to); }
  vec4 c=vec4(toEnc(min(toLin(texelFetch(u_scene,from,0).rgb)/max(pow(u_show,2.2),.02),1.0)),1); vec4 pc=u_pvp*vec4(P,1); float hot=smoothstep(.80,1.0,maxc(c.rgb));      /* sparks and flares burn on their own */
  /* Chains, blades and other thin things are flat cards: round them off towards their outline. */
  vec2 g=vec2(0); float w_=max(1.0,1.6*u_px.y/1080.0); for(int i=0;i<16;i++){ float a=float(i)*.3927; vec2 v=vec2(cos(a),sin(a)); float q=Z(p+ivec2(round(v*w_*(i%2==0?1.0:2.0)))); if(q<=0.0||q>z+.04+.008*z) g+=v; }
  vec3 rx=normalize(wp(uv+vec2(.01,0),1.0)-wp(uv,1.0)),ry=normalize(wp(uv+vec2(0,.01),1.0)-wp(uv,1.0)); n=normalize(n+(rx*g.x+ry*g.y)*.17);
  float thin=sat(length(g)*.35), steel=thin*(1.0-smoothstep(.10,.26,(maxc(c.rgb)-min(c.r,min(c.g,c.b)))/max(maxc(c.rgb),.02)))*(1.0-hot);
  imageStore(i_n,p,vec4(octE(n),octE(n))); imageStore(i_a,p,vec4(toEnc(stone(toLin(c.rgb),mix(u_lift.x,2.3,hot))),1)); imageStore(i_m,p,vec4(mix(.62,.34,steel),steel*.6,0,hot*.8)); imageStore(i_v,p,vec4(uv-(pc.xy/max(pc.w,.05)*.5+.5),pc.w,steel>.25?2.0:1.0)); imageStore(i_z,p,vec4(z)); })";

/* --- gore ---------------------------------------------------------------------
 * Pieces, openings and blood become surfaces like any other, so lamps, bounces,
 * shadows and mirrors treat them the same. Layers: tk_gore_layers.h. */
static const char k_gore_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba16,binding=0) uniform image2D i_n; layout(rgba8,binding=1) uniform image2D i_a; layout(rgba8,binding=2) uniform image2D i_m; layout(rgba16f,binding=3) uniform image2D i_v; layout(r32f,binding=4) uniform image2D i_z;
uniform sampler2D u_gn,u_gm,u_gf,u_gz,u_gv; uniform float u_show;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_px)))) return; vec4 b=texelFetch(u_gm,p,0); if(b.a<.01) return;
  float z=imageLoad(i_z,p).r, s=texelFetch(u_gz,p,0).r; vec4 f=texelFetch(u_gf,p,0); vec3 N=normalize(texelFetch(u_gn,p,0).xyz*2.0-1.0); vec2 uv=(vec2(p)+.5)/u_px;
  if(s>.001){ if(z>0.0&&s>z+.05) return; vec3 P=wp(uv,s),V=normalize(u_eye-P); if(dot(N,V)<0.0) N=normalize(N-1.05*dot(N,V)*V); vec4 pc=u_pvp*vec4(P,1); vec3 alb=toLin(f.rgb); alb=max(mix(vec3(lum(alb)),alb,1.08),0.0)*vec3(.34,.29,.29); alb*=mix(vec3(1),vec3(.62,.34,.32),smoothstep(1.35,2.3,alb.r/max(alb.g,1e-4)));      /* real light does the rest. Torn flesh is dark and red under it: paler, the lumps on the floor were popcorn */
    imageStore(i_n,p,vec4(octE(N),octE(N))); imageStore(i_a,p,vec4(toEnc(alb),b.r)); imageStore(i_m,p,vec4(max(b.b,.10),0,mix(.9,.35,smoothstep(.12,.30,alb.g)),0)); imageStore(i_v,p,vec4(texelFetch(u_gv,p,0).xy,pc.w,3)); imageStore(i_z,p,vec4(s)); return; }
  if(z<=0.0) return;
  /* Skin and lighting use the same shifted camera. Match the nearest limb here
   * so its mark cannot land on the set or on another fighter through a gap. */
  float end_=imageLoad(i_v,p).w, skinZ=-s;
  bool body=abs(end_-2.0)<.5;
  if(body!=(skinZ>0.0)||(body&&abs(z-skinZ)>.003+.0015*z)) return;
  vec4 a=imageLoad(i_a,p),m=imageLoad(i_m,p),n=imageLoad(i_n,p); vec3 alb=toLin(a.rgb), V=normalize(u_eye-wp(uv,z)), D=octD(n.xy); if(dot(N,V)<0.0) N=normalize(N-1.05*dot(N,V)*V);
  if(f.a>.003){ float glow=clamp((1.0-b.a)/.45,0.0,1.0); vec3 k=toLin(f.rgb); alb=mix(alb,k*.6,f.a); D=normalize(mix(D,N,f.a)); m=mix(m,vec4(max(b.b,.10),0,.9*smoothstep(.03,.12,k.r-k.g)*(1.0-glow),glow),f.a); }      /* raw flesh lets light in, coal does not */
  /* Blood fills the cracks first, lets the ground through while it is thin and turns from crimson to nearly black with its depth. It drinks blue even more than green: thin blood is red, never pink. A puddle (b.b 0) is a mirror.
   * u_gn.a: 1 as it left the body, 0 dried brown. */
  float mm=b.r*1.6*(end_>.87?1.0:sat((end_-.55)/.30)); if(mm>.003){ float wet=b.g, fresh=texelFetch(u_gn,p,0).a, flat_=wet*smoothstep(.8,.95,octD(n.zw).y), low=smoothstep(.10,.65,1.0-a.a)+(1.0-smoothstep(.15,.55,lum(alb)/.11))*.35; mm*=1.0+low*1.6*(1.0-smoothstep(.5,1.2,mm));
    /* Blood is level, the ground is not: what stands on a floor fills joints, cracks and pits first and leaves the stones between them dry until there is enough of it. */
    float level=smoothstep(.8,.95,octD(n.zw).y)*(1.0-smoothstep(.01,.05,b.b))*(end_>1.5?0.0:1.0), pit=smoothstep(.10,.55,1.0-a.a); mm=mix(mm,mix(smoothstep(.115,.150,mm)*max(mm-.085,.0),mm+min(mm*8.0,1.3),pit),level);
    float c=1.0-exp(-mm*24.0); vec3 T=exp(-mm*mix(vec3(19.0,40,52),vec3(mix(9.0,24.0,level),mix(38.0,50.0,level),mix(47.0,58.0,level)),fresh)); if(body) T*=mix(vec3(1),vec3(.32,.38,.42),c);      /* on a body it lies thick in cloth and hair */
    vec3 deep=mix(mix(vec3(.022,.0036,.0020),vec3(.0070,.0014,.0010),smoothstep(.04,.45,mm)),mix(mix(vec3(.082,.0011,.0008),vec3(.0100,.0002,.0002),smoothstep(.05,.45,mm)),mix(vec3(.055,.0016,.0013),vec3(.0195,.0012,.0011),smoothstep(.10,.95,mm)),level),fresh); alb*=mix(1.0,mix(1.0/mix(.84,.95,wet),1.0,c),level); vec3 own=alb; alb=alb*T*mix(.84,.95,wet)+deep*(1.0-T.g);
    if(body){ b.b*=.5; float k=smoothstep(.055,.17,mm), pale=.26+1.25*smoothstep(.0,.26,lum(own)); alb=mix(own,mix(own*mix(vec3(.40,.125,.080),vec3(.14,.030,.019),k)+mix(vec3(.040,.0044,.0025),vec3(.018,.0020,.0014),k)*pale,own*mix(vec3(.60,.085,.062),vec3(.24,.017,.013),k)+mix(vec3(.088,.0021,.0015),vec3(.030,.0007,.0006),k)*pale,fresh),1.0-exp(-mm*38.0)); }      /* on a body it soaks in: seams, folds and faces show through where it is thin, and it glistens. As one red over all of him it was a coat of paint: on black leather blood is black */
    if(body) N=normalize(mix(octD(n.zw),N,.38+.62*f.a));      /* let the sheen follow the costume across triangle edges */
    D=normalize(mix(D,N,c*mix(.40,.97,wet*(1.0-smoothstep(.0,.25,b.b)*.50))*mix(1.0,smoothstep(.0,.6,mm),level*.65))); m=mix(m,vec4(mix(.66,mix(mix(.12,.27,sat(flat_*1.2)),mix(.22,.10,smoothstep(.1,.8,mm)),level),wet)+b.b*.28,.10*(1.0-wet),.12*fresh*wet,0),1.0-exp(-mm*70.0));
    /* Deep and wet it is a dark mirror with a red cast: what it mirrors is carried as a metal's, its own colour stays what it was. */
    float gl=end_>1.5?0.0:(1.0-level)*.78*smoothstep(.12,.55,mm)*wet*(1.0-.6*smoothstep(.15,.5,b.b))*mix(.5,1.0,fresh); if(gl>.01){ alb=(mix(alb,min(alb,vec3(.0080,.0006,.0006)),min(gl*1.6,1.0))+vec3(.0250,.0040,.0035)*gl)/(1.0-gl); m.g=gl; }; a.a=mix(a.a,1.0,c*.7); }
  imageStore(i_n,p,vec4(octE(D),n.zw)); imageStore(i_a,p,vec4(toEnc(clamp(alb,0.0,1.0)),a.a)); imageStore(i_m,p,m); })";
/* What flies, hangs in the air or hits the lens goes over the finished light: it moves too
 * fast for any history. s: the picture so far. */
/* Small things in front of the picture: where they hang and fly. The tiles (k_tiles_cs) ask for them too. */
static const char k_motes[] = R"(
uniform vec4 u_lens,u_fire;
float h21(vec2 p){ p=fract(p*vec2(123.34,456.21)); p+=dot(p,p+45.32); return fract(p.x*p.y); }
const vec2 NONE=vec2(-9);
/* a grain of dust: layer by layer in front of the camera, one in some of the cells of a layer. s: number of the layer */
float dustZ(int k){ return 1.5+1.15*float(k); } vec2 dustOn(vec2 q,float s){ return (q+vec2(u_time*.021+s,u_time*-.013+s*.7))*3.1; }
vec2 dustIn(vec2 cell,float s){ return h21(cell+s)>.42?NONE:vec2(.25)+.5*vec2(h21(cell+s+3.1),h21(cell+s+7.9))+.12*vec2(sin(u_time*.7+cell.x*5.0),cos(u_time*.6+cell.y*7.0)); }
/* what flies off a burning body. ph: how much of its life is over */
vec3 sparkAt(int k,out float ph,out float a){ float q=float(k)*3.7, c=u_time*(.30+.34*h21(vec2(q,1.0)))+h21(vec2(q,2.0)), n=floor(c); ph=fract(c); a=h21(vec2(n+3.0,q))*6.2832; vec2 h=vec2(h21(vec2(q,n)),h21(vec2(n,q)))-.5;
  return u_fire.xyz+vec3(h.x*1.2+(h.x*1.1+sin(ph*8.0+a)*.12)*ph,.05+ph*(1.9+1.4*h.y),h.y*1.2+(h.y*1.1+cos(ph*6.5+a)*.12)*ph); }
/* a drop on the lens: its place in heights of the picture, its size; 0: none. h: its own number */
vec3 dropAt(int i,out vec2 h){ h=vec2(h21(vec2(float(i),u_lens.z)),h21(vec2(u_lens.z,float(i)+.5))); if(h21(h+6.0)>u_lens.w) return vec3(0); float ar=u_px.x/u_px.y, big=pow(h21(h+2.2),7.0); vec2 at=(h-.5)*vec2(ar,1.0), m=normalize(at+1e-4);
  at+=m*.16*(1.0-smoothstep(.0,.42,length(at)))+vec2(.5*ar,.5); at.y-=.035*big*u_lens.y*u_lens.y; return vec3(at,.0013+.0125*big); }
)";
static const char k_spray_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_s,u_z,u_fluid,u_fluidn,u_mist,u_glow,u_seen,u_exp,u_fx,u_busy; uniform int u_hasfx; uniform vec2 u_look; uniform vec2 u_range,u_in; uniform float u_near,u_key,u_show,u_fired; uniform ivec3 u_do;                /* blood in the air, mist, how many of the lamps are fires */
vec3 haze(float k){ return k<0.0?mix(vec3(.150,.0050,.0036),vec3(.050,.046,.042),-k):mix(vec3(.150,.0050,.0036),vec3(.50,.48,.46),k); }      /* blood, smoke, steam */
vec3 shine(vec2 q){ return letters(q)?vec3(0):textureLod(u_glow,q,0.0).rgb; }
float vnoise(vec2 p){ vec2 i=floor(p),f=fract(p); f=f*f*(3.0-2.0*f); return mix(mix(h21(i),h21(i+vec2(1,0)),f.x),mix(h21(i+vec2(0,1)),h21(i+vec2(1,1)),f.x),f.y); }
float fbm(vec2 p){ return .55*vnoise(p)+.3*vnoise(p*2.1+17.0)+.15*vnoise(p*4.3+41.0); }
/* Fire seen from the side, 0..1: threads of burning gas that sway, climb and tear apart. p in metres. */
float tongues(vec2 p,float t){ t=mod(t,61.0); float u=p.x+(vnoise(vec2(p.x*4.0+3.0,p.y*2.0-t*2.6))-.5)*.16+(vnoise(vec2(p.x*11.0+9.0,p.y*5.5-t*5.2))-.5)*.05, m=fbm(vec2(u*3.2+5.0,p.y*1.5-t*2.3));
  float a=1.0-abs(2.0*vnoise(vec2(u*15.0,p.y*3.1-t*6.0))-1.0), b=1.0-abs(2.0*vnoise(vec2(u*31.0+7.0,p.y*6.6-t*9.5))-1.0), c=1.0-abs(2.0*vnoise(vec2(u*63.0+3.0,p.y*14.0-t*14.0))-1.0);
  return smoothstep(.44,1.02,(a*.52+b*.31+c*.17)*(.35+1.25*m)); }
float D(float nh,float a){ float d=(nh*a-nh)*nh+1.0; return a/(PI_*d*d); }
vec3 behind(vec2 uv,vec3 or_){ vec4 c=textureLod(u_s,clamp(uv,.001,.999),0.0); return c.a>.5?c.rgb:or_; }
vec3 hang(vec3 q,vec3 vd){ vec3 L=u_ambient+roomAll(q); for(int i=0;i<u_nlights;i++){ vec3 d; float r; vec3 e=lightE(lights[i],q,d,r); L+=e*.35/pow(1.2025-.9*dot(vd,d),1.5)*.6; } return L; }
/* Sparks climb out of a torch, and the air above it trembles. */
vec3 sparks(vec3 d,float sz,out vec2 shake){ vec3 L=vec3(0); shake=vec2(0); float a=max(dot(d.xz,d.xz),1e-6), T=u_time;
  for(int i=0;i<u_do.z;i++){ vec3 b=u_foot[i].xyz; float t0=-dot(u_eye.xz-b.xz,d.xz)/a; vec3 m=u_eye+d*t0; float off=length(m.xz-b.xz), y=m.y-b.y, s=float(i)*17.3, power=u_foot[i].w; if(power<=0.0||t0<.2||off>.5||y<-.3||y>2.4) continue;
    if(t0<sz) shake+=smoothstep(.35,.9,y)*(1.0-smoothstep(1.3,2.2,y))*(1.0-smoothstep(.08,.34,off))*(vec2(noise3(vec3(m.x*9.0+s,m.y*7.0-T*3.1,m.z*9.0)),noise3(vec3(m.z*9.0+s+5.0,m.y*7.0-T*2.7,m.x*9.0)))-.5);
    for(int k=0;k<6;k++){ float q=float(k)*3.7+s, ph=fract(T*(.20+.16*h21(vec2(q,1.0)))+h21(vec2(q,2.0))), turn=floor(T*(.20+.16*h21(vec2(q,1.0)))+h21(vec2(q,2.0))); vec2 h=vec2(h21(vec2(q,turn)),h21(vec2(turn,q)))-.5; vec3 e=b+vec3(h.x*.12+h.x*ph*.55+sin(ph*9.0+q)*.05*ph,.35+ph*1.7,h.y*.12+h.y*ph*.55+cos(ph*7.0+q)*.05*ph)-u_eye; float ez=dot(e,d)/dot(d,d); if(ez>sz||ez<.2) continue; float r=length(d*ez-e)/.0042; L+=vec3(1.0,.36,.07)*exp(-r*r)*pow(1.0-ph,1.5)*14.0*power; } }
  return L; }
/* The colour of burning gas by its heat, 0..1. */
vec3 ember(float h){ vec3 e=mix(vec3(1.0,.085,.006),vec3(1.0,.165,.013),smoothstep(.05,.32,h)); e=mix(e,vec3(1.0,.285,.032),smoothstep(.30,.62,h)); return mix(e,vec3(1.0,.44,.085),smoothstep(.62,1.0,h)); }
/* Painted fire becomes gas. The sprite says where it is hot: red at the tips, yellow inside, white in the middle.
 * Folded sheets that climb on upright planes through the fire say where it burns; what stands between them hides them. */
uniform vec4 u_blaze;
vec3 blaze(vec3 d,float sz,vec3 k0,vec3 kb,out float veil){ vec2 fl=normalize(u_eye.xz-u_blaze.xz+1e-4); vec3 n=vec3(fl.x,0,fl.y),t=vec3(-fl.y,0,fl.x); float dn=dot(d,n), z0=clamp(dn<-1e-3?dot(u_blaze.xyz-u_eye,n)/dn:3.0,.4,14.0);
  float h=pow(max(dot(k0,vec3(.40,.36,.24)),dot(kb,vec3(.40,.36,.24))*.80),.62); vec3 L=vec3(0); veil=0.0;
  for(int j=0;j<3;j++){ float f=float(j), z=z0+(1.0-f)*.19; vec3 q=u_eye+d*z; float s=f*11.7, T=u_time*(1.0+.12*f), u=dot(q,t), v=q.y;
    vec2 w=vec2(noise3(vec3(u*2.1+s,v*1.7-T*1.7,T*.5)),noise3(vec3(u*2.1+s+7.0,v*1.7-T*1.7,T*.5)))-.5; vec3 p=vec3((u+w.x*.34)*7.0+s,(v+w.y*.20)*2.5-T*3.5,T*.8+s);
    float a=noise3(p)*.56+noise3(p*vec3(2.2,2.1,1.3)+3.1)*.29+noise3(p*vec3(4.7,4.3,1.7)+9.2)*.15, fold=1.0-abs(2.0*a-1.0); a=sat((a-.5)*2.1+.5); float b=tongues(vec2(u*(1.0+.10*f)+s,v),T+f*7.3);
    float c=a*(.62+.62*b), g=smoothstep(.05,1.0,h*1.46-(1.0-min(c,1.0))*1.14), hot=g*(.40+.35*fold*fold+.35*b)*(.45+.55*h);
    vec3 e=ember(hot);
    float k=j==0?1.0:j==1?.85:.50; L=L*(1.0-.35*g)+e*(.45*g*g+10.5*hot*hot)*k; veil=1.0-(1.0-veil)*(1.0-.42*g*k); }
  return L; }
vec3 burning(vec3 d,float sz){ vec3 L=vec3(0); float dd=dot(d,d), on=min(1.0,u_fire.w*5.0), px=1.0/(length(u_vp[1].xyz)*u_px.y*.5);
  for(int k=0;k<26;k++){ float ph,a; vec3 e=sparkAt(k,ph,a)-u_eye; float z=dot(e,d)/dd; if(z<.2||z>sz) continue; float R=max(.0038+.0030*h21(vec2(float(k)*3.7,9.0)),z*px*.8), r=length(d*z-e)/R; if(r>3.0) continue;
    L+=mix(vec3(1.0,.42,.09),vec3(1.0,.13,.02),ph)*exp(-r*r)*pow(1.0-ph,1.3)*(.6+.4*sin(u_time*23.0+a*9.0))*on; }
  return L; }
/* Dust hangs in the room and only shows where a lamp reaches it. */
vec3 dust(vec3 d,float sz){ vec3 L=vec3(0), X=normalize(u_cam[0]), Y=normalize(u_cam[1]);
  for(int k=0;k<4;k++){ float z=dustZ(k); if(z>sz) break; vec3 q=u_eye+d*z; float s=float(k)*13.7; vec2 a=dustOn(vec2(dot(q,X),dot(q,Y)),s), cell=floor(a), at=dustIn(cell,s); if(at.x<0.0) continue; float r=length(fract(a)-at)/3.1, R=.0013+.0021*h21(cell+s+1.7), px=1.0/(length(u_vp[1].xyz)*u_px.y*.5/z); R=max(R,px*.7); if(r>R*2.2) continue;
    float w=0.0; int b=-1; vec3 be=vec3(0); for(int i=0;i<u_nlights;i++){ vec3 l; float t; vec3 e=lightE(lights[i],q,l,t); e*=lights[i].c.a; e*=.35+1.3*pow(sat(dot(normalize(d),l)),6.0); if(lum(e)>w){ w=lum(e); b=i; be=e; } }
    if(b<0||w<.02) continue; vec3 l=lights[b].p.xyz-q; float len=length(l); if(trace(q,l/len,.01,max(len-lights[b].p.w-.04,.01),true).tri>=0) continue; L+=be*exp(-r*r/(R*R)*1.4)*(.10+.32*h21(cell+s+5.0))*(.55+.45*sin(u_time*1.9+cell.x*9.0+cell.y*4.0)); }
  return L; }
void main(){ ivec2 p=ivec2(gl_FragCoord.xy); vec4 src=texelFetch(u_s,p,0); o=vec4(src.rgb,0); if(src.a<.5) return; o.a=1.0; int busy=int(texelFetch(u_busy,p/TILE,0).b); if(busy==0) return; float sz=texelFetch(u_z,ivec2(v_uv*u_in),0).r; if(sz<=0.0) sz=60.0; vec3 c=src.rgb;
  float bright=1.0/expose(texelFetch(u_exp,ivec2(0),0),u_look); if((busy&16)!=0) c+=dust(wp(v_uv,1.0)-u_eye,sz);
  if((busy&256)!=0){ vec3 d=wp(v_uv,1.0)-u_eye,dn=normalize(d); vec2 shake=vec2(0),h=u_him.xy-u_eye.xz; float tc=dot(h,d.xz)/max(dot(d.xz,d.xz),1e-5);      /* the air over the pillar trembles, and the blow bends what lies behind it */
    if(tc>.1&&tc<sz+.5){ vec3 m=u_eye+d*tc; float k=(1.0-smoothstep(.40,1.35,length(m.xz-u_him.xy)))*(1.0-smoothstep(1.9,3.3,m.y))*smoothstep(-.05,.25,m.y)*max(u_him.z,.35*u_rite.w); if(k>.01) shake+=k*1.5*(vec2(noise3(vec3(m.xz*8.0,m.y*5.5-u_wave.z*6.0)),noise3(vec3(m.zx*8.0+5.0,m.y*5.5-u_wave.z*5.1)))-.5); }
    if(u_wave.y>.004){ vec3 w=vec3(u_rite.x,.30,u_rite.y)-u_eye; float b=dot(w,dn); vec3 m=dn*b-w; float off=length(m),x=(off-u_wave.x)/(.12+.13*u_wave.x); if(b>0.0&&abs(x)<1.0&&b/length(d)<sz+.4) shake+=vec2(dot(m,normalize(u_cam[0])),dot(m,normalize(u_cam[1])))/max(off,1e-3)*x*(1.0-x*x)*(1.0-x*x)*u_wave.y*13.0; }
    if(dot(shake,shake)>1e-6) c=behind(v_uv+shake*vec2(u_px.y/u_px.x,1.0)*.0055,c); }
  if((busy&(4|8|32|64))!=0){ vec2 shake=vec2(0); vec3 e=vec3(0); if((busy&4)!=0){ vec3 d=wp(v_uv,1.0)-u_eye; e=sparks(d,sz,shake)+torches(u_eye,d,sz,0.0)*u_fired; } float s=(busy&32)==0?0.0:min(textureLod(u_seen,v_uv,0.0).r/512.0,sz); if(s>.1){ vec3 q=wp(v_uv,s); vec2 b=(vec2(noise3(vec3(q.xz*7.0,q.y*5.0-u_time*4.2)),noise3(vec3(q.zx*7.0+9.0,q.y*5.0-u_time*3.7)))-.5)*vec2(.045,.030)/s; vec3 k0=shine(v_uv), kb=k0; for(int i=0;i<14;i++){ float a=float(i)*2.3999632, r=.017*sqrt((float(i)+.5)/14.0); kb+=shine(v_uv+vec2(cos(a)*u_px.y/u_px.x,sin(a))*r); } kb/=15.0;      /* light without fire is mist: no painted blocks, no edge */
    vec3 kw=kb; for(int i=0;i<9;i++){ float a=float(i)*2.3999632; kw+=shine(v_uv+vec2(cos(a)*u_px.y/u_px.x,sin(a))*.026*sqrt(float(i)+.5)); }      /* the white middle of a fire has fire round it */
    float hot=smoothstep(.10,.38,(kw.r-kw.b)/max(maxc(kw),1e-3)); vec3 k=mix(kb,shine(v_uv+b*.6),hot); float i=maxc(k); if(max(i,maxc(kb))>.004){ float veil=0.0; vec3 g=vec3(0); if(hot>.01) g=blaze(wp(v_uv,1.0)-u_eye,sz,k,kb,veil); c*=1.0-mix(.22*sat(i*1.7),.80*veil,hot); e+=mix(k*(.62+1.5*i*i)*(.70+.60*noise3(vec3(q.xz*3.1,q.y*2.3-u_time*.9))),g,hot); } }
    if((busy&64)!=0) e+=burning(wp(v_uv,1.0)-u_eye,sz)*9.0; e*=bright/2.6; if((busy&8)!=0){ float ha=0.0; for(int i=1;i<4;i++) ha+=textureLod(u_fx,v_uv-vec2(0,.030*float(i)),0.0).a*.34; if(ha>.02){ vec2 a=vec2(v_uv.x*u_px.x/u_px.y,v_uv.y)*26.0; shake+=ha*1.6*(vec2(vnoise(a-vec2(0,u_time*5.0)),vnoise(a+vec2(31.0,-u_time*4.3)))-.5); } } if(dot(shake,shake)>1e-7) c=behind(v_uv+shake*.0040,c); c+=e; }

  if((busy&1)!=0){ vec2 e=1.0/vec2(textureSize(u_fluid,0)); vec4 f=texture(u_fluid,v_uv), s1=texture(u_fluid,v_uv+vec2(e.x,0)),s2=texture(u_fluid,v_uv-vec2(e.x,0)),s3=texture(u_fluid,v_uv+vec2(0,e.y)),s4=texture(u_fluid,v_uv-vec2(0,e.y));
    float cov=sat(f.g*.72+.07*(s1.g+s2.g+s3.g+s4.g)); if(u_hasfx!=0) cov*=1.0-.8*texelFetch(u_fx,p,0).a;      /* it boils away in a fire */
    if(cov>.01){ vec4 a=f*2.0+s1+s2+s3+s4; float mm=clamp(a.r/6.0,0.0,14.0), z=clamp(u_near+a.b/max(a.a,1e-6),.1,sz); vec2 x=(texture(u_fluidn,v_uv).rg*2.0+texture(u_fluidn,v_uv+vec2(e.x,0)).rg+texture(u_fluidn,v_uv-vec2(e.x,0)).rg+texture(u_fluidn,v_uv+vec2(0,e.y)).rg+texture(u_fluidn,v_uv-vec2(0,e.y)).rg)/max(a.a,1e-6); x*=min(1.0,.97/max(length(x),1e-3));
      float up=sqrt(1.0-dot(x,x)); vec3 X=normalize(u_cam[0]),Y=normalize(u_cam[1]),Z=normalize(u_cam[2]), N=X*x.x+Y*x.y-Z*up, Q=wp(v_uv,z), V=normalize(u_eye-Q), R=reflect(-V,N); float nv=max(dot(N,V),.04), body=smoothstep(.4,8.0,mm), big=smoothstep(.3,4.0,mm), fat=min(min(texture(u_fluid,v_uv+vec2(e.x*2.5,0)).g,texture(u_fluid,v_uv-vec2(e.x*2.5,0)).g),min(texture(u_fluid,v_uv+vec2(0,e.y*2.5)).g,texture(u_fluid,v_uv-vec2(0,e.y*2.5)).g)); fat=mix(.10,1.0,smoothstep(.2,.9,fat));      /* a thread a few pixels thin is all grazing rim: it mirrored the bright floor from end to end and turned bone-white */
      vec3 E=vec3(0),S=vec3(0),G=vec3(0); float wide=mix(.55,.25,body); int best=-1; float bw=0.0; vec3 be=vec3(0),bs=vec3(0),bg=vec3(0);
      for(int i=0;i<u_nlights;i++){ vec3 l; float r; vec3 e0=lightE(lights[i],Q,l,r); float w=lum(e0); if(w<1e-5) continue; float nl=dot(N,l); vec3 d=e0*sat((nl+wide)/(1.0+wide)), h=normalize(l+V); float ap=.0036+sat(lights[i].p.w/(2.5*r))*.6, n2=.0036/ap; vec3 g=e0*(.04+.96*pow(1.0-sat(dot(V,h)),5.0))*(D(sat(dot(N,h)),ap*ap)*n2*n2*sat(nl*4.0)*.25*PI_), t=e0*pow(sat(dot(-V,l)),4.0);
        E+=d; S+=g; G+=t; if(w>bw){ bw=w; best=i; be=d; bs=g; bg=t; } }
      if(best>=0){ vec3 l=lights[best].p.xyz-Q; float len=length(l); if(trace(Q+N*.012,l/len,.01,max(len-lights[best].p.w-.04,.01),true).tri>=0){ E-=be*.9; S-=bs; G-=bg*.9; } }
      vec3 I=room(Q,N)+u_ambient; float fl=max(lum(I),u_key*.14); I=max(I,vec3(fl)*.8);
      vec3 T=exp(-mm*vec3(2.1,19.0,17.0)), d=behind(v_uv+x*.010*min(mm,3.0)/max(z,.6),c)*T*mix(vec3(1),vec3(.95,.55,.5),1.0-T.g);
      G/=1.0+G*.8; float fin=0.0; for(int i=0;i<u_nlights;i++) if(abs(lights[i].d.w-.88)<.001&&abs(lights[i].k.x-.985)<.001) fin=1.0;      /* the lamp of a kill move: there it stays as bright as it was */ vec3 q=mix(vec3(lum(E+I)),E+I,.4); d+=mix(mix(vec3(.235,.0044,.0036),vec3(.112,.0019,.0017),smoothstep(.3,5.0,mm)),mix(vec3(.250,.0044,.0035),vec3(.155,.0019,.0017),body),fin)*(1.0-T.g)*q/(1.0+.25*(1.0-fin)*max(lum(q)-.5,0.0)); d+=vec3(.30,.0055,.0036)*(G*2.4+I*.38)*exp(-mm*.8)*(1.0-T.g);
      d+=max(I,vec3(u_key*.10))*(.10*pow(sat(R.y),3.0)+.65*smoothstep(.80,.96,R.y))*smoothstep(.4,3.0,mm)*cov*cov;      /* the bright ceiling in every drop */
      float F=min(.035+.965*pow(1.0-nv,5.0),.45); vec2 rs=vec2(dot(R,X),dot(R,Y)); vec3 env=mix(room(Q,R)*1.4+u_ambient,behind(v_uv+rs*vec2(.14*u_px.y/u_px.x,.18),c),.45); d+=env*F*fat*mix(1.1,1.7,body)+S*(mix(.35,3.2,big)/(1.0+lum(S)/(.8*lum(E+I)+.05*u_key)))*cov*cov; c=mix(c,d,cov); } }
  if((busy&2)!=0){ float tr=1.0,kill=0.0; for(int i=0;i<u_nlights;i++) if(abs(lights[i].d.w-.88)<.001&&abs(lights[i].k.x-.985)<.001) kill=1.0;      /* the lamp of a kill (tk_light_render.cpp) */ float thin=mix(1.0,mix(.35,1.0,smoothstep(u_range.y-.2,u_range.y+.8,sz)),kill);      /* who kills stands in the cloud and is still seen */ vec3 ms=vec3(0),La=vec3(-1),Lb,vd=normalize(wp(v_uv,1.0)-u_eye);
    for(int i=0;i<8;i++){ float z=mix(u_range.x,u_range.y,(float(i)+.5)/8.0), front=sat((sz-z)/((u_range.y-u_range.x)/8.0)+.5); if(front<=0.0) break; vec2 t=(vec2(i%4,i/4)+clamp(v_uv,.004,.996))/vec2(4,2), q=texture(u_mist,t).rg; float d=q.r*front*thin; if(d<.0005) continue;
      if(La.x<0.0){ La=hang(wp(v_uv,u_range.x+.12*(u_range.y-u_range.x)),vd); Lb=hang(wp(v_uv,min(u_range.y,sz)),vd); La=mix(La,vec3(.90,.97,1.10)*lum(La),.8*kill); Lb=mix(Lb,vec3(.90,.97,1.10)*lum(Lb),.8*kill);      /* white steam before torches turned brown */ La/=1.0+lum(La)*.9; Lb/=1.0+lum(Lb)*.9; } float a=1.0-exp(-d*.55); ms+=tr*a*haze(clamp(q.g/max(q.r,1e-5),-1.0,1.0))*mix(La,Lb,(float(i)+.5)/8.0)*.5; tr*=1.0-a; }
    tr=max(tr,.55); if(tr<.999) c=c*tr+ms; }                               /* never hides a face */
  if((busy&128)!=0){ vec2 q=vec2(v_uv.x*u_px.x/u_px.y,v_uv.y); float ar=u_px.x/u_px.y, T=0.0, hi=0.0; vec2 bend=vec2(0);
    for(int i=0;i<34;i++){ vec2 h; vec3 a=dropAt(i,h); float r=a.z; if(r<=0.0) continue; vec2 d=(q-a.xy)/r; if(dot(d,d)>5.0) continue; d.y*=d.y>0.0?.62:1.0; float l=length(d)*(1.0+.34*(vnoise(d*1.4+h*40.0)-.5))+.10*(vnoise(d*4.0+h*90.0)-.5); if(l>=1.0) continue; float H=sqrt(1.0-l*l); T=max(T,H*(.45+150.0*r)); bend=-d*r*(1.6-H); hi=max(hi,smoothstep(.975,.998,dot(normalize(vec3(d,H*1.2)),normalize(vec3(-.42,.62,.66))))); }
    if(T>.002){ float k=min(1.0,u_lens.x*1.2); vec3 G=exp(-T*vec3(1.3,5.0,4.7)), e=behind(v_uv+bend*vec2(1.0/ar,1.0)*2.2,c)*G+vec3(.110,.0018,.0015)*(1.0-G.g)*u_key*.60+vec3(hi)*.60*u_key; c=mix(c,e,smoothstep(0.0,.22,T)*k*.92); } }
  if(!any(isnan(c))) o=vec4(min(max(c,0.0),vec3(60)),1); })";

static const char k_down_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba32f,binding=0) uniform writeonly image2D i_t0; layout(rgba16f,binding=1) uniform writeonly image2D i_t1; layout(rgba16f,binding=2) uniform writeonly image2D i_t2;
uniform sampler2D u_n,u_m,u_v,u_z;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_tpx)))) return; ivec2 q=ivec2((vec2(p)+.5)*u_px/u_tpx); float z=texelFetch(u_z,q,0).r; vec4 n=texelFetch(u_n,q,0),m=texelFetch(u_m,q,0),v=texelFetch(u_v,q,0);
  if(z<=0.0){ imageStore(i_t0,p,vec4(0)); imageStore(i_t1,p,vec4(0)); imageStore(i_t2,p,vec4(0)); return; }
  imageStore(i_t0,p,vec4(z,n.zw,v.w)); imageStore(i_t1,p,vec4(n.xy,m.r,m.b)); imageStore(i_t2,p,vec4(v.xyz,m.a)); })";

/* --- paths ------------------------------------------------------------------- */
/* Three kinds of rays, three programs. In one program together they took five times as long. */
static const char k_spot[] = R"(
layout(local_size_x=8,local_size_y=8) in; uniform sampler2D u_t0,u_t1; uniform float u_matte;      /* rougher than u_matte: the probes are mirror enough */
struct Spot{ vec3 P,O,ns,nd,V; float eps,rough,skin; bool body; };
bool spot(ivec2 p,out Spot q){ vec4 g=texelFetch(u_t0,p,0), k=texelFetch(u_t1,p,0); if(g.x<=0.0) return false; vec2 uv=(floor((vec2(p)+.5)*u_px/u_tpx)+.5)/u_px-u_jit;
  q.P=wp(uv,g.x); q.ns=octD(g.yz); q.nd=octD(k.xy); q.V=normalize(u_eye-q.P); q.body=g.w>1.5; q.eps=(q.body?.011:.003)+.0012*g.x; q.O=q.P+q.ns*q.eps; q.rough=k.z; q.skin=k.w; return true; }
/* Two numbers 0..1 that fill the square evenly from picture to picture, and from one spot to its neighbours. */
vec2 even(ivec2 p,int k){ return fract(vec2(ign(vec2(p)),ign(vec2(p)+vec2(47.0,17.0)*float(1+k)))+float((u_frame&1023)+k*389)*vec2(.75487767,.56984029)); }
vec3 tame(vec3 c,float m){ float l=lum(c); return any(isnan(c))||any(isinf(c))?vec3(0):l>m?c*(m/l):c; }
)";
/* Lamps: how much of the light that could arrive does. The lamp that glints here has a shadow of its own (a). */
static const char k_lamps_cs[] = R"(
layout(rgba16f,binding=0) uniform writeonly image2D i_dr; uniform int u_shadows;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_tpx)))) return; Spot q; if(!spot(p,q)){ imageStore(i_dr,p,vec4(0)); return; }
  uint s=seedAt(p,1u); float wrap=q.body?mix(.18,.45,q.skin):.10; vec3 sum=vec3(0); float tot=0.0, gt=0.0; int pick[3]=int[3](-1,-1,-1); float pw[2]=float[2](0.0,0.0); vec3 pe[2]=vec3[2](vec3(0),vec3(0)); float u0=even(p,0).x; vec2 u=vec2(u0,fract(u0+.5)); float a=sat(q.rough*q.rough);
  for(int i=0;i<u_nlights;i++){ vec3 d; float r; vec3 e=lightE(lights[i],q.P,d,r);
    if(q.rough<.62&&dot(q.nd,d)>0.0){ float nh=sat(dot(q.nd,normalize(d+q.V))), b=sat(a+lights[i].p.w/(2.5*r)), k=(nh*b*b-nh)*nh+1.0, w=lum(e)*b*b/(k*k); gt+=w; if(w>0.0&&rnd(s)*gt<=w) pick[2]=i; }
    e*=max(dot(q.ns,d)+wrap,0.0)/(1.0+wrap); float w=lum(e); if(w<=0.0) continue; sum+=e; tot+=w; float c=w/tot; for(int j=0;j<2;j++) if(u[j]<c){ pick[j]=i; pw[j]=w; pe[j]=e; u[j]/=c; } else u[j]=(u[j]-c)/(1.0-c); }
  vec3 rat=vec3(tot>0.0?0.0:1.0); float glint=1.0; const int left=u_shadows; if(tot<=0.0) pick[0]=pick[1]=-1;
  for(int j=left>1?0:1;j<3;j++){ int k=pick[j]; if(k<0||j==2&&!(tot<=0.0)&&(k==pick[1]||left>1&&k==pick[0])) continue;      /* mostly the same lamp: one ray tells both */
    Light l=lights[k]; vec3 c=l.p.xyz-q.O,w=normalize(c),t,b; basis(w,t,b); vec2 h=even(p,1+j); float an=6.2831853*h.x,r=l.p.w*sqrt(h.y); c+=(t*cos(an)+b*sin(an))*r; float len=length(c); vec3 d=c/len; vec3 o=q.O+q.ns*q.eps*3.0*(1.0-sat(dot(q.ns,d)*3.0));
    bool lit=(j<2||dot(q.ns,d)>0.0)&&trace(o,d,.004,max(len-l.p.w*.6-.03,.01),true).tri<0;
    if(j<2){ if(lit) rat+=pe[j]*(tot/pw[j]); } if(k==pick[2]) glint=lit?1.0:0.0; }
  if(tot>0.0) rat=min(rat/(float(left)*max(sum,vec3(1e-5))),vec3(6)); imageStore(i_dr,p,vec4(rat,glint)); })";
/* The room: one traced bounce, the probes know the rest. */
static const char k_bounce_cs[] = R"(
layout(rgba16f,binding=0) uniform writeonly image2D i_sh; layout(rgba16f,binding=1) uniform writeonly image2D i_cc; uniform int u_fast; uniform float u_reach;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_tpx)))) return; Spot q; if(!spot(p,q)){ imageStore(i_sh,p,vec4(0)); imageStore(i_cc,p,vec4(0)); return; }
  uint s=seedAt(p,5u); vec2 u=even(p,5); float f=6.2831853*u.x; vec3 t,b; basis(q.ns,t,b); vec3 d=normalize((t*cos(f)+b*sin(f))*sqrt(u.y)+q.ns*sqrt(max(0.0,1.0-u.y))), L; float far=30.0;
  Hit h=trace(q.O,d,.002,u_reach,false); { if(h.tri<0) L=u_fast!=0?toward(q.P,q.ns,d):sky(d); else { Surf a=surfAt(q.O,d,h,3.5); if(a.back&&a.gone) L=room(q.P,q.ns); else { vec3 k=max(mix(vec3(lum(a.alb)),a.alb,1.45),0.0); L=a.emi*.9+k*(direct(a.p,a.n,s)*1.30+room(a.p,a.n)); far=h.t; } } }
  L=tame(L*mix(vec3(1.10,.99,.90),vec3(.95,1.0,1.08),smoothstep(-.55,.65,d.y)),5.0); float Y=dot(L,vec3(.25,.5,.25)); imageStore(i_sh,p,vec4(d*Y,Y)); imageStore(i_cc,p,vec4(.5*(L.r-L.b),dot(L,vec3(-.25,.5,-.25)),smoothstep(.02,.80,far),0)); })";      /* z: how open this spot is, within half a metre */
/* Mirrors, wet floors, polished steel. a: the glint's shadow, carried on. */
static const char k_mirror_cs[] = R"(
layout(rgba16f,binding=0) uniform writeonly image2D i_sp; uniform sampler2D u_dr; uniform float u_fired;
vec3 vndf(vec3 v,float a,vec2 r){ vec3 h=normalize(vec3(a*v.xy,v.z)); float f=6.2831853*r.x, z=(1.0-r.y)*(1.0+h.z)-h.z, s=sqrt(sat(1.0-z*z)); vec3 c=vec3(s*cos(f),s*sin(f),z)+h; return normalize(vec3(a*c.xy,max(c.z,1e-4))); }
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_tpx)))) return; Spot q; if(!spot(p,q)){ imageStore(i_sp,p,vec4(0)); return; } float glint=texelFetch(u_dr,p,0).a, ro=q.rough; if(ro>=u_matte+.01){ imageStore(i_sp,p,vec4(0,0,0,glint)); return; }
  uint s=seedAt(p,9u); vec2 u=even(p,7); float a=max(ro*ro*mix(.45,1.0,smoothstep(.10,.34,ro)),.0006); vec3 t,b; basis(q.nd,t,b); vec3 v=vec3(dot(q.V,t),dot(q.V,b),max(dot(q.V,q.nd),.02)), m=vndf(v,a,vec2(u.x,u.y*mix(.75,1.0,ro))), H=t*m.x+b*m.y+q.nd*m.z, R=reflect(-q.V,H); float up=dot(R,q.ns); if(up<.01) R=normalize(R+q.ns*(.02-up));
  vec3 C; float len=30.0; if(rnd(s)<smoothstep(.30,.50,ro)*.8){ C=room(q.P,R); len=3.0; }
  else { Hit c=trace(q.O,R,.003,30.0,false); if(c.tri<0) C=sky(R); else { len=c.t; Surf f=surfAt(q.O,R,c,sat(ro*2.0-.25)*4.0+max(0.0,log2(1.0+len*.5)-1.6)); C=f.emi+f.alb*(direct(f.p,f.n,s)+room(f.p,f.n)); } }
  float clear=1.0-smoothstep(.24,.42,ro); C=tame(C,9.0); if(u_fires>0&&clear>0.0) C+=torches(q.O,R,len,1.5+ro*10.0)*(u_fired*clear*.13); C+=shaft_of(q.O,R,len)*(1.1*(1.0-smoothstep(.30,.55,ro)));      /* a wet floor shows their sheen: mirrored whole they were more fires, lying on it */ if(!q.body) C*=1.0+.60*smoothstep(.80,.96,q.ns.y)*(1.0-smoothstep(.08,.20,ro));      /* standing water: the room hangs in it, clear enough to see */ imageStore(i_sp,p,vec4(C,glint)); })";      /* fire in a puddle: its shape, not a lamp's */

/* --- accumulate over time ------------------------------------------------------ */
static const char k_temporal_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in;
layout(rgba16f,binding=0) uniform writeonly image2D o_sh; layout(rgba16f,binding=1) uniform writeonly image2D o_cc; layout(rgba16f,binding=2) uniform writeonly image2D o_dr; layout(rgba16f,binding=3) uniform writeonly image2D o_sp; layout(rgba16f,binding=4) uniform writeonly image2D o_mo;
uniform sampler2D u_t0,u_t1,u_t2,u_p0,u_sh,u_cc,u_dr,u_sp,u_hsh,u_hcc,u_hdr,u_hsp,u_hmo; uniform int u_reset; uniform vec2 u_opx;      /* size of the last picture's rays */
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy), sz=ivec2(u_tpx); if(any(greaterThanEqual(p,sz))) return; vec4 g=texelFetch(u_t0,p,0);
  if(g.x<=0.0){ imageStore(o_sh,p,vec4(0)); imageStore(o_cc,p,vec4(0)); imageStore(o_dr,p,vec4(0)); imageStore(o_sp,p,vec4(0)); imageStore(o_mo,p,vec4(0)); return; }
  vec4 sh=texelFetch(u_sh,p,0),cc=texelFetch(u_cc,p,0),dr=texelFetch(u_dr,p,0),sp=texelFetch(u_sp,p,0); vec4 v=texelFetch(u_t2,p,0); vec3 n=octD(g.yz); float ro=texelFetch(u_t1,p,0).z;
  /* what this frame says about the neighbourhood */
  vec4 m1=vec4(0),m2=vec4(0),s1=vec4(0),s2=vec4(0),a1=vec4(0),a2=vec4(0); vec3 b1=vec3(0),b2=vec3(0); float c=0.0, top=0.0, ls=lum(sp.rgb);
  for(int y=-2;y<=2;y++) for(int x=-2;x<=2;x++){ ivec2 q=clamp(p+ivec2(x,y),ivec2(0),sz-1); vec4 k=texelFetch(u_t0,q,0); if(k.x<=0.0||abs(k.x-g.x)>.05*g.x+.03) continue; vec4 a=texelFetch(u_sh,q,0),b=texelFetch(u_dr,q,0),e=texelFetch(u_sp,q,0); vec3 h=texelFetch(u_cc,q,0).xyz; b1+=h; b2+=h*h; a1+=a; a2+=a*a; m1+=b; m2+=b*b; s1+=e; s2+=e*e; c+=1.0; if(x!=0||y!=0) top=max(top,lum(e.rgb)); }
  if(ls>top*1.15+.01){ vec3 d=sp.rgb*(1.0-(top*1.15+.01)/ls); sp.rgb-=d; s1.rgb-=d; }      /* one bright grain alone is noise */
  c=max(c,1.0); b1/=c; vec3 bv=sqrt(max(b2/c-b1*b1,0.0)); a1/=c; m1/=c; s1/=c; vec4 av=sqrt(max(a2/c-a1*a1,0.0)), mv=sqrt(max(m2/c-m1*m1,0.0)), sv=sqrt(max(s2/c-s1*s1,0.0));
  vec4 hs=vec4(0),hc=vec4(0),hd=vec4(0),hp=vec4(0),hm=vec4(0); float w=0.0;
  if(u_reset==0){ vec2 f=((vec2(p)+.5)/u_tpx-v.xy)*u_opx-.5; ivec2 b=ivec2(floor(f)); vec2 r=f-vec2(b);
    for(int i=0;i<4;i++){ ivec2 o=ivec2(i&1,i>>1), q=b+o; if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,ivec2(u_opx)))) continue; vec4 k=texelFetch(u_p0,q,0); if(k.x<=0.0||abs(k.x-v.z)>.025*v.z+.02||dot(octD(k.yz),n)<.55||abs(k.w-g.w)>.5) continue;
      float t=(o.x==1?r.x:1.0-r.x)*(o.y==1?r.y:1.0-r.y); hs+=t*texelFetch(u_hsh,q,0); hc+=t*texelFetch(u_hcc,q,0); hd+=t*texelFetch(u_hdr,q,0); hp+=t*texelFetch(u_hsp,q,0); hm+=t*texelFetch(u_hmo,q,0); w+=t; } }
  float len=0.0; if(w>.02){ hs/=w; hc/=w; hd/=w; hp/=w; hm/=w; len=hm.w; }
  float speed=length(v.xy*u_px); len=min(len+1.0,64.0); float an=1.0/len;
  float gone=0.0; if(len>1.5){ hs=clamp(hs,a1-av*2.2-.004,a1+av*2.2+.004); hc.xyz=clamp(hc.xyz,b1-bv*vec3(2.2,2.2,1.6)-vec3(.004,.004,.02),b1+bv*vec3(2.2,2.2,1.6)+vec3(.004,.004,.02)); vec4 was=hd; hd=clamp(hd,m1-mv*1.4-.03,m1+mv*1.4+.03); gone=sat(maxc(abs(was.rgb-hd.rgb))*4.0); float k=mix(1.0,2.2,sat(ro*2.0)); hp=clamp(hp,s1-sv*k-.01,s1+sv*k+.01); }
  float ai=max(an,1.0/40.0), ad=max(an,g.w>1.5?1.0/9.0:1.0/14.0), as=max(an,mix(1.0/8.0,1.0/22.0,sat(ro*2.5))); if(speed>1.0&&ro<.3) as=max(as,.18);
  ad=max(ad,.42*gone); vec4 rs=mix(hs,sh,ai), rc=mix(hc,cc,vec4(ai,ai,max(ai,1.0/18.0),ai)), rd=mix(hd,dr,ad), rp=mix(hp,sp,as); vec3 l=vec3(sh.w,lum(dr.rgb),lum(sp.rgb)), mo=mix(hm.xyz,l*l,vec3(ai,ad,as));
  vec3 var=max(mo-vec3(rs.w,lum(rd.rgb),lum(rp.rgb))*vec3(rs.w,lum(rd.rgb),lum(rp.rgb)),0.0); vec3 near=vec3(av.w*av.w,dot(mv.rgb*mv.rgb,vec3(.34)),dot(sv.rgb*sv.rgb,vec3(.34))); if(len<5.0) var=max(var,near);
  rc.w=min(var.x,60000.0); rd.w=min(var.y,60000.0); imageStore(o_sh,p,rs); imageStore(o_cc,p,rc); imageStore(o_dr,p,rd); imageStore(o_sp,p,rp); imageStore(o_mo,p,vec4(mo,len)); })";

/* --- smooth, never across an edge ------------------------------------------------ */
static const char k_atrous_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba16f,binding=0) uniform writeonly image2D o_sh; layout(rgba16f,binding=1) uniform writeonly image2D o_cc; layout(rgba16f,binding=2) uniform writeonly image2D o_dr; layout(rgba16f,binding=3) uniform writeonly image2D o_sp;
uniform sampler2D u_t0,u_t1,u_sh,u_cc,u_dr,u_sp,u_mo; uniform int u_step,u_pass;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy), sz=ivec2(u_tpx); if(any(greaterThanEqual(p,sz))) return; vec4 g=texelFetch(u_t0,p,0), a=texelFetch(u_sh,p,0),b=texelFetch(u_cc,p,0),c=texelFetch(u_dr,p,0),e=texelFetch(u_sp,p,0);
  if(g.x<=0.0){ imageStore(o_sh,p,a); imageStore(o_cc,p,b); imageStore(o_dr,p,c); imageStore(o_sp,p,e); return; }
  vec3 n=octD(g.yz), P=wp((vec2(p)+.5)/u_tpx,g.x); float ro=texelFetch(u_t1,p,0).z; vec4 mo=texelFetch(u_mo,p,0); float len=mo.w;
  float vs=max(mo.z-lum(e.rgb)*lum(e.rgb),0.0); float ka=1.0/(3.0*sqrt(b.w)+.003+.02*a.w), kc=1.0/(2.4*sqrt(c.w)+.015), ke=1.0/(mix(2.0,4.0,sat(ro*2.5))*sqrt(vs)+.006+.04*lum(e.rgb)); float plane=1.0/(.006+.0035*g.x*float(u_step)*.35);
  float spr=mix(.7,40.0,smoothstep(.06,.62,ro)); vec4 sa=a,sb=b,sc=c,se=e; float wa=1.0,wc=1.0,we=1.0,va=b.w,vc=c.w; float lc=lum(c.rgb), le=lum(e.rgb);
  float jit=float((p.x*7+p.y*13+u_frame)&3)*1.5708; mat2 R=u_step>2?mat2(cos(jit*.25),sin(jit*.25),-sin(jit*.25),cos(jit*.25)):mat2(1);
  for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){ if(x==0&&y==0) continue; ivec2 q=p+ivec2(round(R*vec2(x,y)*float(u_step))); if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,sz))) continue; vec4 k=texelFetch(u_t0,q,0); if(k.x<=0.0) continue;
    vec3 Q=wp((vec2(q)+.5)/u_tpx,k.x); float nn=sat(dot(n,octD(k.yz))); float w=(x==0||y==0?.6:.36)*exp(-abs(dot(n,Q-P))*plane-min(length(Q-P)*1.2,3.0)*.5)*(abs(k.w-g.w)<.5?1.0:.05); if(w<.001) continue;
    vec4 qa=texelFetch(u_sh,q,0),qb=texelFetch(u_cc,q,0),qe=texelFetch(u_sp,q,0);
    float ta=w*pow(nn,12.0)*exp(-abs(qa.w-a.w)*ka), d=float(u_step)*length(vec2(x,y)); float te=w*pow(nn,mix(160.0,12.0,sat(ro*2.0)))*exp(-abs(lum(qe.rgb)-le)*ke-d*d/(spr*spr));
    sa+=qa*ta; sb.xyz+=qb.xyz*ta; va+=qb.w*ta*ta; wa+=ta; if(u_pass<4){ vec4 qc=texelFetch(u_dr,q,0); float tc=w*pow(nn,24.0)*exp(-abs(lum(qc.rgb)-lc)*kc); sc.rgb+=qc.rgb*tc; vc+=qc.w*tc*tc; wc+=tc; } se+=qe*te; we+=te; }
  if(u_pass>2) sb.z=b.z*wa;
  if(u_pass>3) { sc=vec4(c.rgb*wc,0); vc=c.w*wc*wc; }                         /* lamp shadows keep their edges */
  if(u_pass>3){ float e1=1.0-sat(dot(n,normalize(u_eye-P))), up=g.w>1.5?1.30+1.3*e1*e1:1.15; sa*=up; sb.xy*=up*1.30; if(g.w<1.5) sb.z=max(wa-(wa-sb.z)*1.25,0.0); }      /* last: warm and cold bounce part; fighters stand off the wall, corners and what lies under a body go dark */
  imageStore(o_sh,p,sa/wa); imageStore(o_cc,p,vec4(sb.xyz/wa,va/(wa*wa))); imageStore(o_dr,p,vec4(sc.rgb/wc,vc/(wc*wc))); imageStore(o_sp,p,se/we); })";

/* --- the air ---------------------------------------------------------------------- */
static const char k_air_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba16f,binding=0) uniform writeonly image2D o_air; uniform sampler2D u_t0,u_hair; uniform vec4 u_fog,u_drift; uniform float u_fogh; uniform vec3 u_lo,u_hi; uniform vec2 u_apx; uniform int u_reset;
/* What hangs in the room: thin haze in slow curtains, and cold smoke that creeps along the foot of the walls; in the ring feet have stirred it away. */
float haze(vec3 q){ vec3 wind=u_time*u_drift.xyz; vec3 w=(q-wind)*vec3(.8,1.1,.8); float a=noise3(w), h=max(q.y,0.0); vec3 l=(q-wind*vec3(.72,.40,.72))*vec3(1.5,3.0,1.5)+(a-.5)*2.0; float b=noise3(l)*.6+noise3(l*2.7+3.7)*.4;
  return .007*pow(u_fog.w/.007,.6)*smoothstep(-.0002,.0022,u_fog.w)*(exp(-h*u_fogh*.45)*(.15+2.4*a*noise3(w*2.7+7.0))+14.0*u_drift.w*exp(-h*2.6)*smoothstep(.45,.78,b)*mix(.12,1.0,smoothstep(1.6,3.3,length(q.xz)))); }
/* What rises from the broken floor round the one who earns his kill: it holds the red light and the shadows of his legs. */
float fume(vec3 q){ if(u_wave.w<=0.0) return 0.0; float r=length(q.xz-u_rite.xy)/(u_rite.z*1.1+.5); if(r>=1.0) return 0.0; float h=max(q.y,0.0); return u_wave.w*(1.0-r*r)*(.15*exp(-h*4.2)+.020*exp(-h*.9))*(.20+1.6*noise3(vec3(q.xz*1.9+vec2(u_wave.z*.18,0),q.y*2.2-u_wave.z*.6))); }
/* Rays that part round a lamp behind a grating. All that a look passes lies on one line out from the lamp in the picture: one number for it, so the rays stay sharp however deep the cone is. */
float shaft(vec3 vd,Light l,int i){ vec3 e=normalize(l.p.xyz-u_eye), a=normalize(cross(l.d.xyz+vec3(.013,0,.017),e)), b=cross(e,a); vec2 w=normalize(vec2(dot(vd,a),dot(vd,b))+1e-6); float k=max(1.0,.33/acos(clamp(l.d.w,-1.0,.9999))), n=noise3(vec3(w*8.0*k,float(i)*7.0+u_time*.03))*.62+noise3(vec3(w*21.0*k,float(i)*9.0-u_time*.025))*.38;      /* a narrow cone holds as many rays as a wide one: it lay whole inside one of them, thirty times brighter one minute than the next */ return .10+2.7*smoothstep(.44,.70,n); }
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,ivec2(u_apx)))) return; vec2 uv=(vec2(p)+.5)/u_apx; uint s=seedAt(p,5u); ivec2 tq=ivec2(uv*u_tpx); vec4 g=texelFetch(u_t0,tq,0); vec3 E=u_eye+(wp(uv,1.0)-u_eye)*g.x; float z=g.x, thin=g.w>1.5?.26:mix(.34,1.0,max(smoothstep(.0,1.1,E.y),smoothstep(2.5,3.5,max(abs(E.x),abs(E.z))))); bool sea=z<=0.0; if(sea) z=10.0;
  vec3 D=wp(uv,1.0)-u_eye; float k=length(D); vec3 r=1.0/mix(D,vec3(1e-6),lessThan(abs(D),vec3(1e-6))); vec3 a=(u_lo-u_eye)*r,b=(u_hi-u_eye)*r; float z0=max(max(max(min(a.x,b.x),min(a.y,b.y)),min(a.z,b.z)),.35), z1=min(min(min(max(a.x,b.x),max(a.y,b.y)),max(a.z,b.z)),z);
  vec3 S=vec3(0); float T=1.0; const int N=12, M=16; float ray[M];
  if(z1>z0){ float j=fract(ign(vec2(p))+float(u_frame&1023)*.61803399), span=(z1-z0)*k; thin*=mix(1.0,smoothstep(.4,2.2,span),smoothstep(.35,.9,z0))*(u_hi.y>5.5?1.0:1.0-smoothstep(max(u_hi.y-1.4,1.8),max(u_hi.y-.8,2.4),u_eye.y+D.y*z1));      /* lit smoke stopped in a hard line where the set stops: at the floor's front edge, before the wall the game leaves out, and at the top of the walls (the box ends .8 above them) */ vec3 vd=D/k; for(int l=0;l<min(u_nlights,M);l++) ray[l]=lights[l].d.w>-1.0&&lights[l].c.a>0.0?shaft(vd,lights[l],l):1.0;
    for(int i=0;i<N;i++){ float x=1.0-(float(i)+j)/float(N), at=mix(z0,z1,1.0-x*sqrt(x)); vec3 q=u_eye+D*at; float ds=span*1.5*sqrt(x)/float(N);      /* closer steps far out, where the smoke lies on the floor */
      vec2 out_=max(max(u_lo.xz-q.xz,q.xz-u_hi.xz),0.0); float d=haze(q)*exp(-dot(out_,out_)*.30)*smoothstep(.6,3.2,at*k)*thin+fume(q)*(g.w>1.5?.40:1.0);      /* the air before the lens stays clear, and what hangs before a fighter or the bloody floor is thinned: they stand out against the lit smoke by the walls */
      if(d<=0.0) continue; float tot=0.0,w0=0.0; vec3 e0=vec3(0); int pick=-1;
      for(int l=0;l<u_nlights;l++){ if(lights[l].c.a<=0.0) continue; vec3 ld; float lr; vec3 e=lightE(lights[l],q,ld,lr)*lights[l].c.a; float c=dot(vd,ld), o=lights[l].d.w; if(o<=-1.0) e*=1.7; else { float k0=max(lights[l].k.x,.86); float g=smoothstep(k0-.05,k0+.03,dot(-ld,lights[l].d.xyz)); if(l<M) g*=ray[l]; e*=mix(1.0,.8/max(lights[l].c.a,.1),lights[l].d.y<-.8?.6:.0); e*=.10+21.0*g*mix(.34,1.0,smoothstep(.2,2.0,q.y)); }      /* the heart of a lamp's cone stands in the air, cut into shafts by its cage, bars and dirt */
        e*=.23/pow(1.2025-.9*c,1.5); float w=lum(e); tot+=w; if(w>0.0&&rnd(s)*tot<=w){ pick=l; w0=w; e0=e; } }
      vec3 L=(u_ambient+roomAll(clamp(q,u_lo,u_hi)))*.06; if(pick>=0){ vec3 c=lights[pick].p.xyz-q; float len=length(c); if(dot(out_,out_)>1e-4||trace(q,c/len,.01,max(len-lights[pick].p.w-.04,.01),true).tri<0) L+=min(e0*(tot/w0)*1.2,vec3(12)); }
      float t=exp(-d*ds); S+=T*(1.0-t)*L*u_fog.rgb; T*=t; } }
  { float m=maxc(S); S*=1.15*m/((m+.030)*(1.0+m*2.2)); }      /* an even veil greys the picture and tells nothing: keep the shafts, let the rest go */ if(maxc(S)>.004){ float in_=0.0,a0=rnd(s)*6.2831853; for(int i=0;i<12;i++){ float a=a0+float(i)*2.3999632; ivec2 q=clamp(tq+ivec2(round(vec2(cos(a),sin(a))*sqrt((float(i)+.5)/12.0)*u_tpx.y*.042)),ivec2(0),ivec2(u_tpx)-1); in_+=texelFetch(u_t0,q,0).x>0.0||letters((vec2(q)+.5)/u_tpx)?1.0:0.0; } in_=smoothstep(.45,1.0,in_/12.0); S*=in_; T=mix(1.0,T,in_); }      /* the black outside takes no smoke: before it a shaft thins out instead of ending in a cut; the letters on the glass are no outside */ vec4 cur=vec4(S,T); if(any(isnan(cur))||any(isinf(cur))) cur=vec4(0,0,0,1);
  float who=g.w>1.5?-1.0:1.0; if(u_reset==0){ vec4 pc=u_pvp*vec4(u_eye+D*min(z*.75,6.0),1); if(pc.w>.05){ vec2 pu=pc.xy/pc.w*.5+.5; if(all(greaterThan(pu,vec2(0)))&&all(lessThan(pu,vec2(1)))){ vec2 hs=vec2(textureSize(u_hair,0)),f=pu*hs-.5; ivec2 b=ivec2(floor(f)),e1=ivec2(hs)-1; vec2 c=f-vec2(b); vec4 h=vec4(0); float w=0.0;      /* only what was the same: before a fighter hangs less, and what he uncovers takes over from beside him */
      for(int i=0;i<4;i++){ ivec2 o=ivec2(i&1,i>>1); vec4 t=texelFetch(u_hair,clamp(b+o,ivec2(0),e1),0); if(t.a*who<=0.0||any(isnan(t))) continue; float k=(o.x==1?c.x:1.0-c.x)*(o.y==1?c.y:1.0-c.y)+.001; h+=k*t; w+=k; }
      for(int i=0;i<24&&(w<.01||i%8!=0);i++){ float a=float(i)*.7854+float(i/8)*.39; vec4 t=texelFetch(u_hair,clamp(ivec2(round(f+vec2(cos(a),sin(a))*(i<8?2.0:i<16?5.0:11.0))),ivec2(0),e1),0); if(t.a*who<=0.0||any(isnan(t))) continue; h+=t; w++; }
      if(w>0.0){ h/=w; h.a=abs(h.a); cur=mix(h,cur,mix(.10,.45,smoothstep(.015,.07,abs(h.a-cur.a)))); } } } }      /* more or less air than before: somebody stepped in or out */
  cur.a*=who; imageStore(o_air,p,cur); })";      /* below nothing: a fighter is behind it */

/* --- light the picture --------------------------------------------------------------- */
/* How far things are at a half, a quarter and an eighth of the size, for looks that go wide: single pixels, no means; below 0 a fighter's.
 * Texel t of level 1, 2, 3 is the pixel t*2+1, t*4+1, t*8+5 of the picture. */
static const char k_coarse_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(r32f,binding=0) uniform writeonly image2D i_a; layout(r32f,binding=1) uniform writeonly image2D i_b; layout(r32f,binding=2) uniform writeonly image2D i_c; uniform sampler2D u_z,u_v;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy),q=p*2+1; if(any(greaterThanEqual(q,ivec2(u_px)))) return; float z=texelFetch(u_z,q,0).r; if(texelFetch(u_v,q,0).w>1.5) z=-z; imageStore(i_a,p,vec4(z));
  if(((p.x|p.y)&1)!=0) return; p>>=1; imageStore(i_b,p,vec4(z)); if((p.x&p.y&1)!=0) imageStore(i_c,p>>1,vec4(z)); })";
/* What of the light over a spot the fighters' limbs take (limbs_to): soft, near them only, without noise. */
static const char k_under[] = R"(
uniform vec4 u_man[4],u_rod[128]; uniform ivec4 u_from; uniform int u_rods; uniform float u_under;
float under(vec3 P,vec3 n){ float o=1.0; for(int s=0;s<4;s++){ vec3 m=u_man[s].xyz-P; if(u_man[s].w<=0.0||dot(m,m)>u_man[s].w*u_man[s].w) continue; int e=s<3?u_from[s+1]:u_rods; for(int i=u_from[s];i<e;i++){ vec4 a=u_rod[i*2]; vec3 ab=u_rod[i*2+1].xyz-a.xyz,d=a.xyz-P; d+=ab*sat(-dot(d,ab)/max(dot(ab,ab),1e-6)); float l=max(length(d),1e-3); if(l>1.7) continue;
    o*=1.0-min(a.w*a.w/(l*l)*5.5,.88)*sat(dot(n,d)/l*.80+.20)*(1.0-smoothstep(.7,1.7,l)); } } return mix(1.0,max(pow(o,1.45),.05),u_under); })";
static const char k_shade_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_scene,u_n,u_a,u_m,u_v,u_z,u_t0,u_t1,u_sh,u_cc,u_dr,u_sp,u_air,u_gore,u_goren,u_depth,u_glow,u_far; uniform vec3 u_ambient; uniform float u_emission,u_floor; uniform int u_view,u_hasgore; uniform float u_fin; uniform float u_wall; uniform vec3 u_rim; uniform vec4 u_kill; uniform float u_damp; uniform int u_lava; uniform float u_show,u_matte;
/* 42 places round a spot: a turn and how far off, in metres. Every third of a turn first: where they meet nothing, that was all. (A uniform: as a constant array every pixel made itself a copy) */
uniform vec3 ROUND[42]=vec3[42](vec3(-.73737,.67549,.02810),vec3(-.98472,-.17417,.04113),vec3(-.46093,-.88744,.05971),vec3(.42382,-.90575,.08250),vec3(.97667,-.21476,.10883),vec3(.76468,.64441,.13827),vec3(-.04613,.99894,.17052),vec3(-.82082,.57119,.20537),vec3(-.95272,-.30386,.24262),vec3(-.33854,-.94095,.28213),vec3(.54075,-.84118,.32378),vec3(.99658,-.08267,.36746),vec3(.67197,.74058,.41309),vec3(-.17886,.98388,.46058),vec3(1.00000,.00000,.02560),vec3(.08742,-.99617,.03168),vec3(.60845,.79359,.03607),vec3(.84375,-.53674,.04680),vec3(-.25959,.96572,.05301),vec3(.93933,.34301,.06688),vec3(-.92433,.38158,.07448),vec3(.29932,.95415,.09091),vec3(-.86523,-.50137,.09969),vec3(-.57509,.81809,.11831),vec3(-.12856,-.99170,.12813),vec3(-.99914,.04137,.14872),vec3(.70879,-.70542,.15947),vec3(-.64076,-.76774,.18186),vec3(.99108,.13328,.19348),vec3(.21941,-.97563,.21752),vec3(.49725,.86761,.22994),vec3(.90776,-.41950,.25554),vec3(-.38598,.92251,.26872),vec3(.88523,.46515,.29578),vec3(-.96695,.25498,.30966),vec3(.16948,.98553,.33812),vec3(-.79069,-.61222,.35268),vec3(-.67900,.73414,.38246),vec3(.00476,-.99999,.39767),vec3(-.99574,-.09216,.42872),vec3(.79648,-.60466,.44455),vec3(-.53272,-.84629,.47681));
float D(float nh,float a){ float d=(nh*a-nh)*nh+1.0; return a/(PI_*d*d); }
/* The traced shadow is half the picture's size and filtered. Where a sole or a fist meets something the picture itself shows what stands in the lamp's way. */
float touch_(vec3 P,vec3 ns,vec3 l,float z,float reach){ float j=.25+.5*fract(ign(gl_FragCoord.xy)+float(u_frame&63)*.61803399); vec3 o=P+ns*(.004+.0022*z); float hit=0.0;
  for(int i=0;i<14;i++){ float f=(float(i)+j)/14.0; float t=reach*f*(.48+.52*f)+.004; vec4 q=u_vp*vec4(o+l*t,1); if(q.w<.05) break; vec2 uv=q.xy/q.w*.5+.5+u_jit; if(any(lessThan(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1)))) break; float d=texelFetch(u_z,ivec2(uv*u_px),0).r, over=q.w-d; if(d>0.0&&over>.003+.0015*z&&over<.20){ hit=1.0-smoothstep(.45,1.0,t/reach); break; } } return 1.0-hit; }
float Vis(float nv,float nl,float a){ float x=nl*sqrt(nv*nv*(1.0-a)+a),y=nv*sqrt(nl*nl*(1.0-a)+a); return .5/max(x+y,1e-4); }
vec3 envB(vec3 f0,float r,float nv){ vec4 q=r*vec4(-1,-.0275,-.572,.022)+vec4(1,.0425,1.04,-.04); float a=min(q.x*q.x,exp2(-9.28*nv))*q.x+q.y; vec2 ab=vec2(-1.04,1.04)*a+q.zw; return f0*ab.x+ab.y; }
void main(){ ivec2 px=ivec2(gl_FragCoord.xy); float z=texelFetch(u_z,px,0).r; vec3 src=texelFetch(u_scene,px,0).rgb; vec2 tu=v_uv;
  vec4 air=vec4(0); { vec2 s=vec2(textureSize(u_air,0)),f=v_uv*s-.5; ivec2 b=ivec2(floor(f)); vec2 r=f-vec2(b); float w=0.0,who=texelFetch(u_v,px,0).w>1.5?-1.0:1.0; for(int y=-1;y<=2;y++) for(int x=-1;x<=2;x++){ vec4 t=texelFetch(u_air,clamp(b+ivec2(x,y),ivec2(0),ivec2(s)-1),0); vec2 d=1.0-abs(vec2(x,y)-r)*.5; float k=max(d.x*d.y,0.0)*(t.a*who>0.0?1.0:.02); air+=k*vec4(t.rgb,abs(t.a)); w+=k; } air/=max(w,1e-6); }      /* a fighter and the wall behind him do not share their air */
  if(u_view==11){ float d=texelFetch(u_depth,px,0).r; o=vec4(d<-.5?1.0:0.0,d>.5?fract(d/512.0):0.0,d==0.0?.4:0.0,1); return; }
  if(z<=0.0){ float d=texelFetch(u_depth,px,0).r; bool hud=d<-.5; vec3 v=toLin(src);
    if(u_sticks>0&&!hud&&maxc(src)>.004){ vec2 o; int i=stick(gl_FragCoord.xy,o); if(i>=0){ ivec2 a=beside(gl_FragCoord.xy,i,o); v=texelFetch(u_z,a,0).r>0.0?vec3(0):toLin(texelFetch(u_scene,a,0).rgb); } }      /* what lies beside it */
    if(u_wave.w>.01&&!hud){ int on=0,un=0,top=int(u_px.y)-1; for(int i=2;i<=40&&(on==0||un==0);i+=2){ int s=max(i*int(u_px.y)/1440,1); if(on==0&&px.y+s<=top&&texelFetch(u_z,px+ivec2(0,s),0).r>0.0) on=s; if(un==0&&px.y>=s&&texelFetch(u_z,px-ivec2(0,s),0).r>0.0) un=s; }
      if(on>0&&un>0){ vec2 a=(vec2(px+ivec2(0,on))+.5)/u_px,b=(vec2(px-ivec2(0,un))+.5)/u_px; v+=mix(texture(u_air,a).rgb*inside(wp(a-u_jit,texelFetch(u_z,px+ivec2(0,on),0).r)),texture(u_air,b).rgb*inside(wp(b-u_jit,texelFetch(u_z,px-ivec2(0,un),0).r)),float(on)/float(on+un)); } }      /* some sets have a slit between floor and wall: the red haze before it is not to have one */
    if(d>.5&&u_lava!=0) for(int a=0;a<2;a++){ ivec2 w=ivec2(0),q=px; vec3 e=v; for(int i=2;i<22;i++){ int s=i&1; q[a]=clamp(px[a]+(s*2-1)*(i*(i+14)*int(u_px.y)/30000),0,int(u_px[a])-1); if(w[s]<1){ w[s]=texelFetch(u_z,q,0).r>0.0?1:texelFetch(u_depth,q,0).r==0.0?2:0; if(w[s]>1) e=toLin(texelFetch(u_scene,q,0).rgb); } } if(w.x+w.y==3) v=e; }      /* a sliver of the console's wall past ours */ if(hud&&maxc(src)<.14){ int m=0; for(int i=0;i<8;i++){ float t=float(i)*.7854; m+=int(texelFetch(u_depth,clamp(px+ivec2(round(vec2(cos(t),sin(t))*2.0)),ivec2(0),ivec2(u_px)-1),0).r<-.5); } hud=m>5; } o=hud?vec4(0):vec4(u_lava!=0?v*.40:v,1);      /* the red card under the cage: about as dark as the game paints it */ return; }
  vec4 n4=texelFetch(u_n,px,0),a4=texelFetch(u_a,px,0),m4=texelFetch(u_m,px,0),v4=texelFetch(u_v,px,0); vec3 nd=octD(n4.xy),ns=octD(n4.zw); vec3 P=wp(v_uv-u_jit,z),V=normalize(u_eye-P); bool body=v4.w>1.5; if(v4.w>2.1&&v4.w<2.5) discard;      /* k_flesh_fs lights them */
  float cold=0.0; vec3 alb=toLin(a4.rgb); if(body&&v4.w<2.5) alb/=1.0+.42*maxc(alb); if(!body){ float hi=maxc(alb),k=smoothstep(.30,.62,(alb.b-max(alb.r,alb.g))/max(hi,1e-4)); alb=mix(alb,vec3(.80,.93,1.14)*mix(lum(alb),hi,.42),k); cold=k; }      /* no stone is ultramarine: a kill move of 1998 threw that on it, and it stuck to the paint */ float ao=a4.a, rough=m4.r, metal=m4.g, skin=m4.b, emit=m4.a, wet=0.0, coatR=.1; vec3 coatN=nd;
  if(u_hasgore!=0){ float f=texelFetch(u_gore,px,0).a; if(f>.01){ wet=texelFetch(u_goren,px,0).g*f; coatR=.09; } }
  /* A kill move. `far_`: how far this lies from the two, whom the lamp above them (tk_light_render.cpp, its cone tells it) points out. */
  float far_=0.0,blood=wet; if(u_fin>0.0){ blood=max(blood,smoothstep(.55,.85,(alb.r-max(alb.g,alb.b))/max(alb.r,1e-4))*(1.0-(body?smoothstep(.15,.24,m4.r):smoothstep(.30,.48,m4.r)))); for(int i=0;i<u_nlights;i++) if(abs(lights[i].d.w-.88)<.001&&abs(lights[i].k.x-.985)<.001) far_=(1.0-(1.0-smoothstep(.7,3.7,length(P.xz-lights[i].p.xz+vec2(1.3,.8))))*(1.0-.75*smoothstep(.8,2.6,P.y)))*u_fin;
    if(!body){ float lit=0.0; for(int i=0;i<u_fires;i++) lit=max(lit,1.0-smoothstep(.40,1.90,length((P-lights[i].p.xyz-vec3(0,.30,0))*vec3(1,.85,1)))); far_=mix(far_,-u_fin,lit); } far_=mix(far_,min(far_,.30),u_wave.w);      /* the stone round a burning torch stays lit, as in 1998: a flame before a black wall looks pasted on. Below 0: brighter than the floor under the two */
    if(!body&&cold>0.0){ alb*=mix(vec3(1),vec3(.48,.43,.40),cold*u_fin); cold*=1.0-.75*u_fin; } }      /* the floor is dark wet stone, not a grey sheet */
  float damp=0.0; if(!body&&z<14.0&&u_lava==0&&ns.y>.70){ float n=noise3(P*vec3(1.3,2.0,1.3)+7.0)*.65+noise3(P*vec3(4.1,3.0,4.1))*.35; damp=smoothstep(.70,.95,ns.y)*smoothstep(.40,.62,n)*(1.0-smoothstep(.3,.9,metal)*.4)*mix(.06,.48,u_damp); if(damp>wet){ wet=damp; coatR=.34; coatN=normalize(mix(ns,nd,.42)); } } float end_=v4.w>.87?1.0:sat((v4.w-.55)/.30); wet*=end_;      /* the floor is never dry: a film of water, thicker here and there */      /* raw flesh is wet: a clear coat over it */
  /* gloss that a pixel cannot resolve becomes roughness instead of sparkle */
  vec3 dx=dFdx(nd)*u_crisp,dy=dFdy(nd)*u_crisp; rough=sqrt(sqrt(min(rough*rough*rough*rough+min(.42*(dot(dx,dx)+dot(dy,dy)),.18),1.0)));
  /* bring the traced light up to this pixel without crossing an edge */
  vec4 sh=vec4(0),sp=vec4(0); vec3 cc=vec3(0),dr=vec3(0); float W=0.0; { vec2 f=v_uv*u_tpx-.5; ivec2 b=ivec2(floor(f)); vec2 r=f-vec2(b); float best=-1.0; ivec2 bq=b;
    for(int i=0;i<4;i++){ ivec2 k=ivec2(i&1,i>>1),q=clamp(b+k,ivec2(0),ivec2(u_tpx)-1); vec4 g=texelFetch(u_t0,q,0); if(g.x<=0.0) continue; float w=((k.x==1?r.x:1.0-r.x)*(k.y==1?r.y:1.0-r.y)+.02)*exp(-abs(g.x-z)/(.02*z+.01))*pow(sat(dot(octD(g.yz),ns)),8.0)*(abs(g.w-v4.w)<.5?1.0:.02)+1e-6; sh+=w*texelFetch(u_sh,q,0); cc+=w*texelFetch(u_cc,q,0).xyz; dr+=w*texelFetch(u_dr,q,0).rgb; sp+=w*texelFetch(u_sp,q,0); W+=w; } if(W>0.0){ sh/=W; cc/=W; dr/=W; sp/=W; } else dr=vec3(.5); }
  vec3 ind=max(vec3(sh.w+cc.x-cc.y,sh.w+cc.y,sh.w-cc.x-cc.y),0.0); vec3 mean=sh.xyz/max(sh.w,1e-4);
  vec3 f0=mix(vec3(mix(.04,.028,skin)),alb,metal), dif=alb*(1.0-metal); float a=max(rough*rough,.002),a2=a*a, nv=clamp(dot(nd,V),.03,1.0), cnv=clamp(dot(coatN,V),.03,1.0), ca=max(coatR*coatR,.002);
  vec3 nr_=mix(nd,ns,.82*skin), ng_=mix(nd,ns,.45*skin); vec3 nr=dot(nr_,nr_)>1e-12?normalize(nr_):nd, ng=dot(ng_,ng_)>1e-12?normalize(ng_):nd; vec3 E=vec3(0),S=vec3(0),C=vec3(0),thru=vec3(0); vec3 wrap=skin*vec3(.42,.16,.07);
  /* The outline of a fighter against what lies well behind: `rimd` points out of the body, `line` is 1 on the last finger's breadth. */
  float fo=u_px.y*.5*length(vec2(u_vp[0][1],u_vp[1][1])),line=0.0; vec3 rimd=vec3(0),rimE=vec3(0); if(body){ vec2 od=vec2(0); float r=max(.0115*fo/z,1.3); for(int k=0;k<16;k++){ float an=(float(k&7)+(k<8?.5:0.0))*.7853982; vec2 q=vec2(cos(an),sin(an)); float qz=texelFetch(u_z,clamp(px+ivec2(round(q*max(k<8?r*1.25:r*.55,1.0))),ivec2(0),ivec2(u_px)-1),0).r; od+=.5*q*(qz<=0.0?1.0:smoothstep(.10,.40,qz-z)); } float n=length(od); line=pow(sat(n/2.5),1.3);      /* two rings: it falls off inwards as light does. One ring gave an even band with a hard inner edge, the look of a cut-out */      /* a second literal: the compiler takes 16000 characters in one )" R"( */ if(n>1e-3) rimd=(normalize(u_cam[0])*od.x+normalize(u_cam[1])*od.y)/n; }
  // Accumulate the cinematic floor and torch weights while selecting the two
  // shadow casters. They use the very same unoccluded lamp samples.
  float allLight=1e-4, fxLight=0.0, fireLight=0.0, pyre=0.0;
  bool pastKey=false;
  int near1=-1,near2=-1; { float w1=0.0,w2=0.0; for(int i=0;i<u_nlights;i++){
    vec3 l; float dist;
    vec3 energy=lightE(lights[i],P,l,dist);
    float w=lum(energy)*max(dot(ns,l),0.0);
    if(u_fin>0.0&&!body){
      allLight+=w;
      if(i<u_fires) fireLight+=w*(1.0-smoothstep(.7,2.4,dist));
      if(pastKey){
        fxLight+=w;
        if(lights[i].k.y>10.5) pyre=w*(1.0-smoothstep(1.2,2.8,length(P.xz-lights[i].p.xz)));
      }
      if(abs(lights[i].d.w-.88)<.001&&abs(lights[i].k.x-.985)<.001) pastKey=true;
    }
    if(w>w1){ w2=w1; near2=near1; w1=w; near1=i; } else if(w>w2){ w2=w; near2=i; } } if(w2<.25*w1) near2=-1; if(z>9.0||v4.w>1.1&&v4.w<1.4) near1=near2=-1; }
  for(int i=0;i<u_nlights;i++){ vec3 l; float dist; vec3 e=lightE(lights[i],P,l,dist); if(!body) e*=smoothstep(-.10,.05,dot(ns,l));      /* a lamp behind a wall does not light the relief on its front */ if(maxc(e)<1e-5) continue; if(i<u_fires) e*=mix(.25,1.0,smoothstep(.12,.55,dist)); if(i==near1||i==near2) e*=mix(1.0,touch_(P,ns,l,z,body?.20:.46),body?.85:.96); vec3 c=vec3(dot(nr,l),dot(ng,l),dot(nd,l)); vec3 k=skin>.01?clamp((c+wrap)/((1.0+wrap)*(1.0+wrap)),0.0,1.0):vec3(max(c.z,0.0)); E+=e*k; if(line>.0) rimE+=e*sat(dot(rimd,l)+.10)*sat(.72-dot(V,l));
    float nl=c.z; if(nl>0.0){ vec3 h=normalize(l+V); float nh=sat(dot(nd,h)),vh=sat(dot(V,h)); float ap=sat(a+lights[i].p.w/(2.5*dist)), n2=(a/ap)*(a/ap); vec3 F=f0+(1.0-f0)*pow(1.0-vh,5.0); S+=e*F*(D(nh,ap*ap)*n2*Vis(nv,nl,a2)*nl*PI_)*(i<u_fires?(u_matte>.42?smoothstep(.24,.42,m4.r):1.0)*smoothstep(.20,.80,dist):1.0);
      if(!body&&skin>.05){ float q=.10; S+=e*.022*skin*(D(nh,q*q)*Vis(nv,nl,q*q)*nl*PI_); } }
    if(wet>.01){ float cl=max(dot(coatN,l),0.0); vec3 h=normalize(l+V); float nh=sat(dot(coatN,h)),vh=sat(dot(V,h)),ap=sat(ca+lights[i].p.w/(2.5*dist)); C+=e*((.04+.96*pow(1.0-vh,5.0))*D(nh,ap*ap)*(ca/ap)*(ca/ap)*Vis(cnv,cl,ca*ca)*cl*PI_); }
    if(skin>.05) thru+=e*pow(sat(dot(V,-normalize(l+ns*.35))),3.0)*sat(.35-dot(ns,l)); }
  /* half a hand's breadth round a sole, a pipe, a skirting board: too fine for the traced light */
  /* a second literal: the compiler takes 16000 characters in one )" R"( */ float near_=0.0; if(!body&&z<14.0&&!(v4.w>1.1&&v4.w<1.4)){ float tn=6.2831853*fract(ign(gl_FragCoord.xy)+float(u_frame&63)*.61803399),cx=cos(tn),sx=sin(tn); vec3 nv_=ns*u_cam; vec2 g=nv_.xy*2.0/u_px; float c0=dot(nv_,vec3((gl_FragCoord.xy/u_px-u_jit)*2.0-1.0,1.0));      /* how high over the plane of this spot a pixel lies: depth*(g*way+c0)-z*c0 */
    for(int b=0;b<42;b+=7){ if(b==14&&near_<=0.0) break; float S_[7]; vec2 Q[7];      /* seven at a time, so that the card fetches them together */
      for(int j=0;j<7;j++){ vec3 w=ROUND[b+j]; float r=max(w.z*fo/z,1.5); vec2 q=gl_FragCoord.xy+vec2(cx*w.x-sx*w.y,sx*w.x+cx*w.y)*r; int L=clamp(findMSB(int(r))-2,1,3); ivec2 t=min(max(ivec2(q)-(1<<(L-1))+1,ivec2(0))>>L,max(textureSize(u_far,L-1)-1,ivec2(0))); Q[j]=vec2((t<<L)+(L==3?5:1))+.5; S_[j]=any(lessThan(q,vec2(0)))||any(greaterThanEqual(q,u_px))?0.0:texelFetch(u_far,t,L-1).r; }
      for(int j=0;j<7;j++){ float qz=abs(S_[j]); if(qz<=0.0||qz*(dot(g,Q[j]-gl_FragCoord.xy)+c0)-z*c0<=.0014) continue; vec3 d=wp(Q[j]/u_px-u_jit,qz)-P; float l=length(d),up=dot(ns,d)/max(l,1e-4); if(up<=.06||l>=.58) continue; bool who=S_[j]<0.0; near_+=max(up-(who?.06:.14),0.0)*(who?1.45*(1.0-smoothstep(.20,.58,l)):1.0-smoothstep(.14,.44,l)); } } } near_=sat(1.0-near_*(.25/3.0)*(1.0-smoothstep(9.0,14.0,z))); near_*=near_;      /* it goes out slowly: a limit at nine metres lay as a line across the floor under their feet */
  float vis=lum(dr); vec3 dk=min(dr,vec3(1.6)); dk*=body?mix(.45,1.25,smoothstep(.05,.75,vis)):mix(.35,1.48,smoothstep(.12,.92,vis)); E*=dk; S*=mix(sat(sp.w),min(vis,1.5),smoothstep(.55,.62,m4.r)); C*=min(vis,1.5);
  float shut=1.0-smoothstep(.0,.80,cc.z); E*=(1.0-(body?.36:.55)*shut)*mix(1.0,near_,.72); S*=(1.0-.6*shut)*mix(1.0,near_,.75);      /* where something stands close: the foot on the floor, the floor under the foot */
  if(!body||v4.w>2.9){ float un=under(P,ns); E*=mix(1.0,un,.86); ind*=un; S*=mix(1.0,un,.70); C*=mix(1.0,un,.70); sp.rgb*=mix(1.0,un,.45); }
  if(body&&v4.w<2.5){ float low=1.0-smoothstep(-.02,.62,P.y),dn=.55+.45*sat(.5-.8*ns.y),k=1.0-.52*low*dn*u_under; E*=k; ind*=k*k; S*=mix(1.0,k,.6); }      /* and the floor takes light from shins and feet: they shone down to the sole on a dark floor */
  /* bounced light arrives mostly from `mean`; detail normals feel that */
  float bend=clamp(1.0+1.5*dot(mean,nd-ns),.25,2.2); if(body){ float dye=mix(.50,.90,u_wave.w); E=mix(vec3(mix(lum(E),maxc(E),.25)),E,dye); S=mix(vec3(lum(S)),S,dye); thru*=.22; } ind=max(mix(vec3(lum(ind)),ind,body?.50:1.18),0.0)*mix(body?.88:.80,1.08,smoothstep(.0,.8,vis));      /* a lamp tints a fighter, it does not dye him; no furnace shines through his thighs */ vec3 I=ind*bend;
  float crev=mix(ao*ao,1.0,.15); vec3 aoc=mix(vec3(crev),vec3(1),.35*clamp(alb,0.0,1.0)); I*=aoc*(1.0-.80*shut)*near_; E*=mix(1.0,ao,.55); S*=mix(1.0,ao*ao,.6); if(body) S*=mix(.22,1.0,smoothstep(.02,.26,dot(nd,V))); { float top=maxc(S), from=body?.8:.55, k=body?1.3:1.1; if(top>from) S*=(from+log(1.0+(top-from)*k)/k*(body?.8:.60))/top; }      /* the console's coarse outlines glint only softly; a lamp mirrored in steel or water shines, it does not burn a hole in the picture */
  { float t=lum(E)+lum(I),g=clamp(pow(max(t,1e-3)/.62,body?.12:.36),body?.88:.78,body?1.2:1.50); E*=g; I*=g; if(!body) S*=min(g,1.15); E=mix(E,lum(E)*vec3(.92,1.36,1.95),cold*.6); if(!body) E*=1.0+.22*u_fin;
    if(u_fin>0.0&&!body&&far_<1.0){
      E=mix(E,lum(E)*vec3(.40,.80,4.6),.80*u_fin*(1.0-u_wave.w)*sat(1.0-far_)*(1.0-fxLight/allLight)*(1.0-smoothstep(.04,.22,pyre/allLight))*smoothstep(.55,.85,ns.y)*(1.0-blood)); }      /* a kill move of 1998 stands in a pool of blue light on the floor. What is spilt in it stays red, and the lamps that come after the one over the two (fire, flash, sparks) keep their own colour. Round a burning body the pool is orange, as in 1998 (its lamp alone reaches 11 m) */
    if(u_fin>0.0){ if(body){ vec3 X=normalize(u_cam[0]),F=normalize(u_cam[2]),kl=normalize(X*.92+vec3(0,.80,0)-F*.30),bl=normalize(F*.85+vec3(0,.70,0)-X*.65);      /* a hard key from the side, a cold lamp behind the other shoulder */
        float ks=touch_(P,ns,kl,z,.42); vec3 kc=vec3(1.0,.90,.76)*1.35*ks*u_fin*(1.0-.62*u_wave.w), kk=skin>.01?clamp((vec3(dot(nr,kl),dot(ng,kl),dot(nd,kl))+wrap)/((1.0+wrap)*(1.0+wrap)),0.0,1.0):vec3(sat(dot(nd,kl)));
        // A soft camera-side fill keeps shadowed faces legible during close shots.
        float fill=(1.0-smoothstep(.04,.48,lum(E+I)))*u_fin*u_kill.a;
        I+=vec3(.13,.14,.17)*fill*mix(.45,1.0,nv)*ao;
        E*=1.0-.42*u_fin; I*=1.0-.40*u_fin; E+=kc*kk*mix(1.0,ao,.5);
        vec3 h=normalize(kl+V); float nh=sat(dot(nd,h)),kq=max(a,.05); S+=kc*(f0+(1.0-f0)*pow(1.0-sat(dot(V,h)),5.0))*min(D(nh,kq)*Vis(nv,sat(dot(nd,kl)),a2)*sat(dot(nd,kl))*PI_,1.4)*(.35+.65*skin);
        // Saturate the back light, leaving the neutral key on faces.
        vec3 backLight=mix(u_rim,u_kill.rgb*(lum(u_rim)/max(.35,lum(u_kill.rgb))),.58*u_kill.a);
        rimE+=backLight*.7*u_fin*sat(dot(rimd,bl)+.35); float eg=pow(1.0-sat(dot(nd,V)),2.2)*sat(dot(nd,bl)+.15); S+=backLight*eg*.7*ao*u_fin; }
      else { float k=mix(1.0-.50*u_fin,.20,far_),q=mix(1.0-.30*u_fin,.26,far_); if(far_>.01) k=mix(k,.40,fireLight/allLight);      /* the wall round a torch stays lit, as in 1998 */
        { float up=u_fin*(1.0-smoothstep(.55,.85,ns.y))*(1.0-blood); up*=1.0/(1.0+pow((lum(E)+lum(I))/.35,2.0)); float n=.88*up*min(u_wall,1.0); E=mix(E,vec3(lum(E)),n)*(1.0+u_wall*up); I=mix(I,vec3(lum(I)),n)*(1.0+u_wall*up); }      /* rooms whose walls 1998 left lit: see kill_walls(). A burning body needs no help */
        E*=k*(1.0+1.2*blood); I*=q*(1.0+.8*blood); S*=k; C*=mix(k*.6,1.0,blood);      /* blood keeps the light of ordinary play; the damp stone round it does not glitter like gold leaf */ ind*=mix(1.0,.22,far_); sp.rgb*=mix(1.0,.30,far_)*mix(1.0,min(1.0,.22/max(maxc(sp.rgb),1e-4)),u_fin*(1.0-.7*blood)); }      /* a torch mirrored in a puddle is no second fire */ } }
  /* a second literal: a compiler need not take one of more than 16000 characters )" R"( */      /* a lamp makes a pool, and leaves the corners to the dark; the fighters stay out of that dark */
  { float k=.85*smoothstep(.45,.95,1.0-min(dif.g,dif.b)/max(dif.r,1e-5)); E.r=max(E.r,k*lum(E)); I.r=max(I.r,k*lum(I)); }      /* blood under the moon is red, not black */ vec3 R=reflect(-V,nd); vec3 wide=ind*clamp(.55+1.1*dot(mean,R),.1,2.0); vec3 refl=mix(sp.rgb,wide,smoothstep(u_matte*.74,u_matte*.98,rough)); float so=sat(pow(nv+ao,exp2(-16.0*rough-1.0))-1.0+ao);
  vec3 env=envB(f0,rough,nv)*refl*so; float bq=alb.r/max(alb.g,1e-4), fl_=body?0.0:smoothstep(.8,.95,ns.y), bm=fl_*smoothstep(.10,.45,metal)*smoothstep(2.2,3.6,bq), bp=fl_*(1.0-smoothstep(.02,.20,metal))*smoothstep(4.0,8.0,bq)*smoothstep(.02,.06,skin)*(1.0-smoothstep(.13,.17,skin)), bl_=max(bm,bp), pool=fl_*(1.0-smoothstep(.12,.34,m4.r))*(1.0-bl_);      /* on a floor: marks of blood, its pools, water */
  /* Scale both the lamp glint and its reflected surroundings, including the finisher key. */
  float gloss=body?mix(.14,.56,metal)*mix(.48,1.0,smoothstep(.005,.12,maxc(alb))):mix(.46,1.0,bl_);
  // Smooth leather catches a wider sheen than cloth. Keep wet and metallic
  // highlights on the existing reflection path.
  if(body) {
    float finish=(1.0-metal)*(1.0-sat(wet))*(1.0-sat(skin));
    gloss*=1.0+finish*(.32-.48*smoothstep(.34,.78,rough));
  }
  S*=gloss; env*=gloss;
#define BLD(v,k) v=mix(v,vec3(lum(v))*vec3(1.12,.95,.90),k*smoothstep(.0,.35,(max(v.b,v.g)-v.r)/max(maxc(v),1e-5))); v*=mix(vec3(1),mix(vec3(1.05,.29,.26),vec3(1.0,.86,.78),smoothstep(.09,.40,maxc(v))),k);
  vec3 bloodT=mix(vec3(1),vec3(1.0,.45,.38),bl_); env*=(1.0+.55*pool)*mix(vec3(1),vec3(1.0,.45,.38),bm); BLD(env,bp) env/=1.0+1.6*bp*maxc(env); S=mix(S,vec3(lum(S))*2.2*vec3(1.0,.93,.90),bm*.8)*(1.0+.4*bp); BLD(S,bp) BLD(C,bl_)      /* what a pool of blood mirrors is red */ vec3 c=(dif+vec3(.013,.012,.0095)*(pool*end_)*(1.0-smoothstep(.1,.5,metal)))*(E+I+u_ambient*u_floor)+(S+env)*end_;      /* standing water is murky, not a hole */ c+=dif*vec3(1.0,.16,.06)*thru*skin*.5*min(vis+.25,1.0);
  if(body){ vec3 up=vec3(0,1,0), back=normalize(vec3(-V.x,.55,-V.z)); float gr=sat(dot(ns,V)), e=pow(1.0-gr,2.6)*smoothstep(-.05,.16,gr)*sat(dot(ns,back)*.7+.42)*sat(ao*1.2); c+=u_rim*e*(.016+dif*1.35)*(1.0+wet); float hi=smoothstep(-.25,.75,dot(rimd,normalize(vec3(0,1,0)-normalize(u_cam[0])*.8))); line*=sat(ao*1.3)*sat(1.3*dot(nd,rimd)-.12)*smoothstep(-.02,.30,P.y); c+=.50*line*((.008+dif)*min(mix(vec3(lum(rimE)),rimE,.5)*(.35+.65*min(vis,1.0)),vec3(2.4))*1.3+u_rim*(.02+min(dif,vec3(.35))*.7)*hi); c+=dif*mix(vec3(lum(u_rim)),u_rim,.30)*(.22+.15*ns.y)*ao;
    // Soft bounce on shadowed, camera-facing planes. Preserve occlusion,
    // black costume details and the key light on the bright side.
    float fill=(1.0-smoothstep(.018,.16,lum(c)))*ao*sat(.48+.52*ns.y)*smoothstep(.04,.75,gr);
    c+=fill*(dif+.006*sat(skin))*mix(vec3(.095,.102,.12),vec3(.19,.145,.12),sat(skin));
    if(u_hue.w>0.0&&v4.w>2.03&&v4.w<2.09){ vec3 hell=mix(vec3(1.0,.055,.018),u_hue.rgb*u_hue.rgb,.16); float low=1.0-smoothstep(.1,1.5,P.y); c+=hell*u_hue.w*ao*(line*(.20+dif*2.2)*2.6+pow(1.0-gr,2.8)*smoothstep(-.05,.16,gr)*(.06+dif*1.6)*2.2+(dif+.014)*(.30+.70*low)*(.10+1.25*sat(.30-.70*nd.y))*1.5); } }      /* a rim lights his paint: without `dif` it is one pale line round everything */   /* a stage light behind every fighter */
  if(u_fin>0.0&&blood>.01){ vec3 F=normalize(u_cam[2]),bl=normalize(vec3(F.x,abs(F.y)+.42,F.z)),h=normalize(bl+V); vec2 q=P.xz*13.0+P.y*5.0; vec3 nb=normalize(nd+(body?.10:.30)*vec3(noise3(vec3(q,1.0))+.5*noise3(vec3(q*2.7,4.0))+.22*noise3(vec3(q*7.1,2.0))-.86,0,noise3(vec3(q,9.0))+.5*noise3(vec3(q*2.7,7.0))+.22*noise3(vec3(q*7.1,5.0))-.86));
        float cl=max(dot(nb,bl),0.0),g=(.04+.96*pow(1.0-sat(dot(V,h)),5.0))*D(sat(dot(nb,h)),.0009)*.030*Vis(nv,cl,.0081)*cl*PI_; g/=1.0+g; c+=mix(vec3(.62,.05,.035),vec3(1.0,.80,.74),smoothstep(.25,.85,g))*1.6*g*blood*u_fin*(1.0-.8*far_); }      /* small and sharp, and only its core is white: a broad one cut off flat looked like spilt milk */
  if(wet>.01){ vec3 F=vec3(.04+.96*pow(1.0-cnv,5.0)); vec3 cr=mix(sp.rgb,wide,smoothstep(.4,.62,coatR)); if(maxc(sp.rgb)<=0.0) cr=wide; cr*=bloodT; { float t=maxc(C); if(!body&&t>.55) C*=(.55+log(1.0+(t-.55)*1.1)*.55)/t; }      /* as S: a lamp in water burns no hole */ c=c*(1.0-F*wet)+(C+cr*F)*wet*mix(.38,1.0,max(blood,bl_)); }
  if(!body&&(u_rite.w>.002||u_wave.y>.002)&&ns.y>.75&&P.y<.22) c=broken(c,dif,nd,V,P,ao,z/fo*mix(1.0,1.0/max(V.y,.12),.45),wet);
  if(emit>.01){ float fl=1.0; vec3 g=alb*emit*u_emission; c=mix(c,c*.35+g,sat(emit*1.2)); }
  if(u_view==1) c=nd*.5+.5; else if(u_view==2) c=alb; else if(u_view==3) c=vec3(rough,metal,skin); else if(u_view==4) c=E; else if(u_view==5) c=I; else if(u_view==6) c=S+env; else if(u_view==7) c=dr; else if(u_view==8) c=vec3(v4.w>1.5?1:0,abs(v4.w-1.25)<.1?1:0,abs(v4.w-.9)<.05?1:.25*z/4.0); else if(u_view==9) c=air.rgb; else if(u_view==16) c=vec3(cc.z,sp.w,1.0); else if(u_view==10) c=ns*.5+.5; else if(u_view==13) c=src; else if(u_view==14) c=toEnc(texelFetch(u_glow,px,0).rgb); else { if(u_fin>0.0) air.rgb*=mix(1.0-.60*u_fin,.12,far_);      /* what lies far from the two is a tenth as bright: a veil that kept its strength would be all one sees there */
    c=c*air.a+air.rgb; }      /* the lamp's shaft hangs beside the two: against a dark wall it would draw the eye */
  if(u_view==0&&(!body||v4.w>2.9)) c*=mix(1.0,inside(P),body?1.0-smoothstep(.12,.45,P.y):1.0);      /* and what lies there of a body goes dark with the floor */ if(any(isnan(c))||any(isinf(c))) c=vec3(0); o=vec4(min(c,vec3(60)),1); })";

/* Where a set simply stops (tk_light_edges.h), its light goes out before the edge is reached: 0 at the edge, 1 well inside. */
static const char k_edge[] = R"(
uniform sampler3D u_edge; uniform vec4 u_edge_at; uniform vec3 u_edge_n; uniform float u_edge_w;      /* at: first sample, metres between two | w: how wide, 0 off */
float inside(vec3 P){ if(u_edge_w<=0.0) return 1.0; float d=textureLod(u_edge,((P-u_edge_at.xyz)/u_edge_at.w+.5)/u_edge_n,0.0).r*3.0; if(d>=u_edge_w*1.4) return 1.0;
  float n=noise3(P*.9+11.0)*.55+noise3(P*2.6+5.0)*.30+noise3(P*7.0)*.15, w=u_edge_w*(.60+.80*n), f=smoothstep(.10,1.0,d/w); return f*f; }      /* no ruler's line: the dark reaches in further here than there */
)";
/* --- steady picture ------------------------------------------------------------------ */
/* Every picture of the world samples other spots of its pixels. The window has more pixels than the world: each one
 * collects what fell close to it, and what it collected before follows the motion. alpha: 0 letters and bars,
 * .5 .. 1 how much is known about the pixel. */
/* What the steady picture needs to know of what the console drew: where nothing of the world shows. */
static const char k_panel[] = R"(
uniform sampler2D u_cur,u_whole,u_scene; uniform vec2 u_in;
vec2 hill(vec2 x){ x=abs(x); return mix(.75-x*x,.5*(1.5-x)*(1.5-x),step(.5,x)); }      /* and a round one over three, to weigh the neighbours */
bool panel(ivec2 p){ if(texelFetch(u_whole,p,0).r>=-.5) return false; if(maxc(texelFetch(u_scene,p,0).rgb)>=.14) return true; int m=0; for(int i=0;i<8;i++){ float t=float(i)*.7854; m+=int(texelFetch(u_whole,clamp(p+ivec2(round(vec2(cos(t),sin(t))*2.0)),ivec2(0),ivec2(u_px)-1),0).r<-.5); } return m>5; })";
/* The same with DLSS or FSR (tk_light_upscale.cpp). First what they want: top-down, the world alone, how close it is, and where it was, in its own pixels. */
static const char k_feed_fs[] = R"(
layout(location=0) out vec4 o; layout(location=1) out float o_d; layout(location=2) out vec2 o_m; uniform sampler2D u_cur,u_v,u_z; uniform float u_near;
void main(){ ivec2 top=textureSize(u_cur,0)-1,p=ivec2(gl_FragCoord.xy); p.y=top.y-p.y; vec4 c=texelFetch(u_cur,p,0);
  if(c.a<.5){ ivec2 at=p; c=vec4(0,0,0,1); for(int r=1;r<=3&&at==p;r++) for(int i=0;i<8;i++){ ivec2 q=clamp(p+ivec2(i%3==0?-r:i%3==1?r:0,i<3?-r:i<6?r:0),ivec2(0),top); vec4 t=texelFetch(u_cur,q,0); if(t.a>=.5){ c=t; at=q; break; } } p=at; }      /* letters over the picture: what is beside them goes on */
  if(any(isnan(c))||any(isinf(c))) c=vec4(0); float z=texelFetch(u_z,p,0).r; o=vec4(clamp(c.rgb,0.0,6e4),1); o_d=z>0.0?min(u_near/z,1.0):0.0; vec2 m=texelFetch(u_v,p,0).xy; o_m=any(isnan(m))?vec2(0):vec2(-m.x,m.y)*vec2(top+1); })";
/* And back: their picture the right way up, with the holes the console's own picture shows through. */
static const char k_after_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_up;
void main(){ ivec2 p=ivec2(gl_FragCoord.xy),top=ivec2(u_in)-1; vec2 spot=(v_uv+u_jit)*u_in; ivec2 c=clamp(ivec2(floor(spot)),ivec2(0),top); float n=0.0;
  for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) if(texelFetch(u_cur,clamp(c+ivec2(x,y),ivec2(0),top),0).a>=.5){ vec2 b=hill(vec2(c)+vec2(x,y)+.5-spot); n+=b.x*b.y; }
  if(n<.02){ o=vec4(0); return; } vec3 r=max(texelFetch(u_up,ivec2(p.x,int(u_px.y)-1-p.y),0).rgb,0.0); if(any(isnan(r))||any(isinf(r))) r=vec3(0); o=vec4(r,panel(p)?0.0:1.0); })";
static const char k_taa_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_hist,u_v,u_z; uniform int u_reset,u_smooth; vec2 spot;      /* the pixel's place in the world's picture */
vec3 fwd(vec3 c){ return c/(1.0+maxc(c)); } vec3 inv(vec3 c){ return c/max(1.0-maxc(c),1e-3); }
vec3 ycc(vec3 c){ return vec3(dot(c,vec3(.25,.5,.25)),.5*(c.r-c.b),dot(c,vec3(-.25,.5,-.25))); } vec3 rgb(vec3 c){ return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z); }
vec3 cubic(vec2 uv){ vec2 s=u_px,p=uv*s,c=floor(p-.5)+.5,f=p-c; vec2 w0=f*(-.5+f*(1.0-.5*f)),w1=1.0+f*f*(-2.5+1.5*f),w2=f*(.5+f*(2.0-1.5*f)),w3=f*f*(-.5+.5*f),w=w1+w2; vec2 a=(c-1.0)/s,b=(c+w2/w)/s,d=(c+2.0)/s;
  vec3 r=textureLod(u_hist,vec2(b.x,a.y),0.0).rgb*w.x*w0.y+textureLod(u_hist,vec2(a.x,b.y),0.0).rgb*w0.x*w.y+textureLod(u_hist,b,0.0).rgb*w.x*w.y+textureLod(u_hist,vec2(d.x,b.y),0.0).rgb*w3.x*w.y+textureLod(u_hist,vec2(b.x,d.y),0.0).rgb*w.x*w3.y; return max(r/(w.x*w0.y+w0.x*w.y+w.x*w.y+w3.x*w.y+w.x*w3.y),0.0); }
vec3 at_(vec2 d){ vec4 c=textureLod(u_cur,(spot+d)/u_in,0.0); return fwd(c.rgb/max(c.a,.3)); }
/* one picture alone: smoothed along its edges */
vec3 along(){ vec3 c=at_(vec2(0)); if(u_smooth==0) return c; float m=lum(c),a=lum(at_(vec2(-1,-1))),b=lum(at_(vec2(1,-1))),d=lum(at_(vec2(-1,1))),e=lum(at_(vec2(1,1))); float lo=min(m,min(min(a,b),min(d,e))),hi=max(m,max(max(a,b),max(d,e))); if(hi-lo<max(.03,hi*.12)) return c;
  vec2 v=vec2(-((a+b)-(d+e)),(a+d)-(b+e)); v=clamp(v/(min(abs(v.x),abs(v.y))+max((a+b+d+e)*.03,.004)),-6.0,6.0); vec3 A=.5*(at_(v*(-1.0/6.0))+at_(v*(1.0/6.0))),B=A*.5+.25*(at_(v*-.5)+at_(v*.5)); float l=lum(B); return l<lo||l>hi?A:B; }
/* Lanczos over two pixels, by the square of the distance */
float lanczos(float x){ if(x>=4.0) return 0.0; float a=.4*x-1.0,b=.25*x-1.0; return (1.5625*a*a-.5625)*b*b; }
void main(){ ivec2 p=ivec2(gl_FragCoord.xy); bool flat_=panel(p); spot=(v_uv+u_jit)*u_in; ivec2 top=ivec2(u_in)-1,c=clamp(ivec2(floor(spot)),ivec2(0),top),best=c; float grow=u_px.x/u_in.x, usual=min(1.08/(grow*grow),1.0);
  vec3 m1=vec3(0),m2=vec3(0),s=vec3(0),lo=vec3(9),hi=vec3(-9); float n=0.0,W=0.0,ws=0.0,zb=1e9;      /* s: this picture at this place, W: how close to it one of its pixels fell */
  for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){ ivec2 q=clamp(c+ivec2(x,y),ivec2(0),top); vec4 t=texelFetch(u_cur,q,0); if(t.a<.5) continue; vec3 e=ycc(fwd(t.rgb)); vec2 v=vec2(c)+vec2(x,y)+.5-spot,b=hill(v); float d=dot(v,v),w=lanczos(d),wb=b.x*b.y; m1+=e*wb; m2+=e*e*wb; n+=wb; s+=e*w; ws+=w; if(d<1.0){ lo=min(lo,e); hi=max(hi,e); } W+=exp(-d*grow*grow*2.9); float z=texelFetch(u_z,q,0).r; if(z>0.0&&z<zb){ zb=z; best=q; } }
  if(n<.02){ o=vec4(0); return; }
  s=ws>.2&&lo.x<9.0?clamp(s/ws,lo,hi):m1/n; W=min(W,1.0); vec2 mv=texelFetch(u_v,best,0).xy,pu=v_uv-mv; float N=0.0,sp=length(mv*u_px),far_=0.0; vec3 e=s;
  if(u_reset==0&&all(greaterThan(pu,vec2(0)))&&all(lessThan(pu,vec2(1)))) N=max(textureLod(u_hist,pu,0.0).a*2.0-1.0,0.0)*16.0;
  if(N>.01){ e=ycc(fwd(cubic(pu))); m1/=n; vec3 sd=sqrt(max(m2/n-m1*m1,0.0))*mix(2.3,1.7,sat(sp*2.0)),d=e-m1; far_=maxc(abs(d/(sd+1e-4))); if(far_>1.0) e=m1+d/far_; N*=1.0-.55*sat(far_-1.0); }
  float quick=sat(N/(4.0*usual))*(1.0-sat((far_-1.0)*2.0)); if(quick<1.0) s=mix(ycc(along()),s,quick);
  N=min(N,usual*mix(mix(12.0,19.0,sat(grow*2.0-2.0)),6.0,sat(sp*.05))); W=max(mix(W,usual,.7*sat(sp*.1)),.25*usual); vec3 r=inv(max(rgb((e*N+s*W)/(N+W)),0.0)); if(any(isnan(r))) r=vec3(0);
  o=vec4(r,flat_?0.0:.5+.5*min((N+W)/16.0,1.0)); })";

/* --- glow and film ---------------------------------------------------------------------- */
static const char k_bloom_down_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_s,u_fx,u_exp; uniform vec2 u_e,u_look; uniform int u_first,u_hasfx; uniform float u_knee; float key_=1.0;
vec4 S(vec2 k){ vec4 c=textureLod(u_s,v_uv+k*u_e,0.0); if(u_first!=0){ if(u_hasfx!=0){ vec4 f=textureLod(u_fx,v_uv+k*u_e,0.0); c.rgb=c.rgb*(1.0-f.a)+f.rgb/key_; } c.rgb*=c.a; float l=maxc(c.rgb); c.rgb*=mix(.12,1.0,smoothstep(u_knee*.9,u_knee*3.2,l*key_)); c.rgb=min(c.rgb,vec3(14)); c*=1.0/(1.0+l*.35); } return c; }      /* only what truly burns glows; an eighth of the rest comes along and tells the film how bright a place is */
void main(){ if(u_first!=0) key_=expose(texelFetch(u_exp,ivec2(0),0),u_look); vec4 a=S(vec2(-2,2)),b=S(vec2(0,2)),c=S(vec2(2,2)),d=S(vec2(-2,0)),e=S(vec2(0)),f=S(vec2(2,0)),g=S(vec2(-2,-2)),h=S(vec2(0,-2)),i=S(vec2(2,-2)),j=S(vec2(-1,1)),k=S(vec2(1,1)),l=S(vec2(-1,-1)),m=S(vec2(1,-1)); o=e*.125+(a+c+g+i)*.03125+(b+d+f+h)*.0625+(j+k+l+m)*.125; o.a=1.0; })";
static const char k_bloom_up_fs[] = R"(
in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_s,u_b; uniform vec2 u_e; uniform float u_mix;
void main(){ vec4 r=vec4(0); for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) r+=textureLod(u_s,v_uv+vec2(x,y)*u_e,0.0)*(x==0?2.0:1.0)*(y==0?2.0:1.0); o=vec4(textureLod(u_b,v_uv,0.0).rgb+r.rgb/16.0*u_mix*vec3(.88,.76,.60),1); })";
static const char k_meter_cs[] = R"(
layout(local_size_x=40,local_size_y=24) in; layout(rgba16f,binding=0) uniform image2D i_e; uniform sampler2D u_s,u_v; uniform int u_reset; uniform float u_dt,u_show,u_fin,u_hold; shared int bin[24],skin[24],n,b,ls,ws;
void main(){ int me=int(gl_LocalInvocationIndex); if(me<24) bin[me]=skin[me]=0; if(me==0) n=b=ls=ws=0; barrier();
  vec2 uv=(vec2(gl_LocalInvocationID.xy)+.5)/vec2(40,24); vec4 c=textureLod(u_s,uv,0.0); if(c.a>.4){ float k=exp(-3.0*dot(uv-.5,uv-.5)), e=log2(max(lum(c.rgb),.0015)); atomicAdd(ls,int(k*e*1024.0)); atomicAdd(ws,int(k*1024.0)); int at=clamp(int((e+9.0)*2.0),0,23); atomicAdd(bin[at],1); atomicAdd(n,1); if(abs(textureLod(u_v,uv,0.0).w-2.0)<.4){ atomicAdd(skin[at],1); atomicAdd(b,1); } }
  barrier(); if(me!=0) return; float l=float(ls)/1024.0,w=float(ws)/1024.0;
  float m=w>8.0?l/w:-3.2, top=-9.0; int left=n/40; for(int i=23;i>=0;i--){ left-=bin[i]; if(left<0){ top=float(i)*.5-8.5; break; } }      /* what the brightest fortieth of the picture reaches: it may glow, not burn out */
  float man=-9.0; left=b/9; if(b>11) for(int i=23;i>=0;i--){ left-=skin[i]; if(left<0){ man=float(i)*.5-8.5+.75*u_fin; break; } }      /* under the lamp of a kill move pale skin and wet cloth keep their colour */
  vec4 h=imageLoad(i_e,ivec2(0)); if(u_reset!=0||h.y<.5) h=vec4(m,1,top,man); if(u_show>.93){ float u_dt_=u_dt*(1.0-u_hold);      /* the fire of the kill move's moment is to be seen as bright as it is: the eye does not shut before it */ h.x+=(m-h.x)*(1.0-exp(-u_dt_*1.6)); h.z+=(top-h.z)*(1.0-exp(-u_dt_*(top>h.z?7.0:2.0))); h.w+=(man-h.w)*(1.0-exp(-u_dt_*(man>h.w?7.0:1.2))); } imageStore(i_e,ivec2(0),h); })";
/* How far a thing goes while the shutter is open; faces and fists stay sharp, only what is faster than a punch leaves a short trail. */
static const char k_smear[] = R"(
uniform sampler2D u_v; uniform vec4 u_focus,u_look; uniform vec2 u_in;
float on_=0.0;      /* how far the shutter has come in at this pixel */
vec2 smear(ivec2 p,float z){ vec4 v=texelFetch(u_v,p,0); vec2 m=v.xy*u_px*u_focus.w; float l=length(m); if(v.w>1.9&&v.w<3.5) m*=min(max(l-u_look.z/max(z,.3),0.0),u_px.y*mix(.009,.003,u_look.w))/max(l,1e-4);      /* a head that is thrown in a kill stays a face */
  else m*=smoothstep(.0030,.0185,l/u_px.y);      /* the game's camera glides in uneven steps, five pixels now and ten the next time: the set stays sharp until it tears past, or every other picture would be a soft one */ return m; }
)";
/* What there is to do in every tile of the window; in most there is neither a trail nor anything in front of the picture. First each tile
 * by itself: middle and spread of its trails, and what shows there. Then what reaches in from around, and what its place alone tells.
 * 1 blood in the air, 2 mist, 4 over a torch, 8 fire below, 16 dust or embers, 32 painted light, 64 sparks of a burning body, 128 drops on the lens,
 * 256 the hot air of a kill move's moment */
static const char k_tiles_cs[] = R"(
layout(local_size_x=8,local_size_y=8) in; layout(rgba16f,binding=0) uniform writeonly image2D i_o; uniform sampler2D u_z,u_own,u_fluid,u_mist,u_glow,u_fx; uniform int u_around,u_hasfx; uniform ivec3 u_do; uniform vec4 u_foot[8];
/* One group per tile. Keep the original sample grid, including partial edge tiles. */
shared vec4 bounds_[64];
shared int flags_[64];
void own(ivec2 t,vec2 T){ vec2 a=vec2(t)*T,lo=vec2(1e4),hi=vec2(-1e4); ivec2 n=ivec2(ceil(T*u_in*.5)); float wet=0.0,mist=0.0,hot=0.0,glow=0.0;
  ivec2 lane=ivec2(gl_LocalInvocationID.xy);
  for(int y=lane.y;y<n.y;y+=8) for(int x=lane.x;x<n.x;x+=8){ vec2 uv=min(a+(vec2(x,y)+.5)/vec2(n)*T,1.0); ivec2 q=min(ivec2(uv*u_in),ivec2(u_in)-1); float z=texelFetch(u_z,q,0).r; vec2 m=smear(q,z>0.0?z:60.0); lo=min(lo,m); hi=max(hi,m);
    if(u_do.x!=0) wet=max(wet,textureLod(u_fluid,uv,0.0).g); if(u_hasfx!=0) hot=max(hot,textureLod(u_fx,uv,0.0).a); else glow=max(glow,maxc(textureLod(u_glow,uv,0.0).rgb)); }
  if(u_do.y!=0) for(int i=int(gl_LocalInvocationIndex);i<288;i+=64) mist=max(mist,textureLod(u_mist,(vec2(i%4,i/4%2)+clamp(a+(vec2(i/8%6,i/48)+.5)/6.0*T,.004,.996))/vec2(4,2),0.0).r);
  int j=int(gl_LocalInvocationIndex);
  bounds_[j]=vec4(lo,hi);
  flags_[j]=(wet>.002?1:0)|(mist>.0004?2:0)|(hot>.004?8:0)|(glow>.002?32:0);
  for(int stride=32;stride>0;stride/=2){
    barrier();
    if(j<stride){
      vec4 b=bounds_[j+stride];
      lo=min(lo,b.xy); hi=max(hi,b.zw);
      bounds_[j]=vec4(lo,hi);
      flags_[j]|=flags_[j+stride];
    }
  }
  if(j==0) imageStore(i_o,t,vec4((lo+hi)*.5,length(hi-lo)*.5,flags_[0]));
}
int reach(ivec2 t,ivec2 lo,ivec2 hi,int what){ int f=0; ivec2 top=imageSize(i_o)-1; for(int y=lo.y;y<=hi.y;y++) for(int x=lo.x;x<=hi.x;x++) f|=int(texelFetch(u_own,clamp(t+ivec2(x,y),ivec2(0),top),0).w); return f&what; }
/* is there one of a layer's grains in this tile? at: its middle on the layer, in cells; e: half of it, and the size of a grain */
bool among(vec2 at,vec2 e,float s){ for(int i=0;i<4;i++){ vec2 cell=floor(at+e*(vec2(i&1,i>>1)*2.0-1.0)), g=dustIn(cell,s); if(g.x>=0.0&&all(lessThan(abs(cell+g-at),e))) return true; } return false; }
void main(){
  vec2 T=float(TILE)/u_px;
  if(u_around==0){ own(ivec2(gl_WorkGroupID.xy),T); return; }
  ivec2 t=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(t,imageSize(i_o)))) return;
  vec2 lo=vec2(1e4),hi=vec2(-1e4); for(int i=0;i<9;i++){ vec4 v=texelFetch(u_own,clamp(t+ivec2(i%3,i/3)-1,ivec2(0),imageSize(i_o)-1),0); lo=min(lo,v.xy-v.z); hi=max(hi,v.xy+v.z); }
  float tall=u_px.y/float(TILE); int f=reach(t,ivec2(-1),ivec2(1),3)|(u_hasfx!=0?reach(t,ivec2(-1,-ceil(.09*tall)),ivec2(1,0),8):reach(t,ivec2(-ceil(.08*tall)-1.0),ivec2(ceil(.08*tall)+1.0),32));
  vec2 uv=(vec2(t)+.5)*T, e=vec2(length(u_cam[0]),length(u_cam[1]))*T; vec3 d=wp(uv,1.0)-u_eye, X=normalize(u_cam[0]), Y=normalize(u_cam[1]); float wide=e.x+e.y, dd=dot(d,d), px=1.0/(length(u_vp[1].xyz)*u_px.y*.5);      /* e: half a tile, one metre away */
  for(int i=0;i<u_do.z;i++){ vec3 b=u_foot[i].xyz; float z=-dot(u_eye.xz-b.xz,d.xz)/max(dot(d.xz,d.xz),1e-6), m=wide*z*1.2; vec3 q=u_eye+d*z-b; if(u_foot[i].w>0.0&&z>.1&&length(q.xz)<.5+m&&q.y>-.3-m&&q.y<2.4+m) f|=4; }
  for(int k=0;k<4;k++){ float z=dustZ(k), s=float(k)*13.7; vec3 q=u_eye+d*z; if(among(dustOn(vec2(dot(q,X),dot(q,Y)),s),(e*z+.009+px*z*2.0)*3.1,s)) f|=16; }
  if(u_wave.y>.004) f|=256; else if(u_him.z>.02||u_rite.w>.05){ float z=dot(u_him.xy-u_eye.xz,d.xz)/max(dot(d.xz,d.xz),1e-6),m=wide*z*1.2; vec3 q=u_eye+d*z; if(z>.1&&length(q.xz-u_him.xy)<1.35+m&&q.y>-.1-m&&q.y<3.3+m) f|=256; }
  if(u_fire.w>.01) for(int k=0;k<26;k++){ float ph,a; vec3 q=sparkAt(k,ph,a)-u_eye; float z=dot(q,d)/dd; if(z>.1&&length(d*z-q)<z*(wide+px*3.0)+.022) f|=64; }
  if(u_lens.x>.003){ float ar=u_px.x/u_px.y; for(int i=0;i<34;i++){ vec2 h; vec3 a=dropAt(i,h); if(a.z>0.0&&length(max(abs(a.xy-uv*vec2(ar,1))-T*.5*vec2(ar,1),0.0))<a.z*2.3) f|=128; } }
  imageStore(i_o,t,vec4(length(max(abs(lo),abs(hi))),length(hi-lo),f,0)); })";
static const char k_film_fs[] = R"(
uniform int u_edge_card; in vec2 v_uv; layout(location=0) out vec4 o; uniform sampler2D u_s,u_scene,u_bloom,u_exp,u_z,u_glow,u_fx,u_small,u_busy,u_fluid; uniform int u_hasfx; uniform vec3 u_gain; uniform vec4 u_grade; uniform vec4 u_set; uniform vec4 u_crt; uniform int u_view; uniform float u_show;      /* u_show: how much of the arena the game shows */
/* look: exposure adapt - finisher | grade: saturation contrast bloom - | set: tonemap sharpen vignette grain | crt: mode strength, brightness and one over gamma of the player */
vec3 neutral(vec3 c){ float s=.76,d=.24,p=maxc(c); if(p<s) return c; float n=1.0-d*d/(p+d-s); c*=n/p; float g=1.0-1.0/(.15*(p-n)+1.0); return mix(c,vec3(n),g); }
vec3 aces(vec3 c){ const mat3 a=mat3(.59719,.07600,.02840,.35458,.90834,.13383,.04823,.01566,.83777), b=mat3(1.60475,-.10208,-.00327,-.53108,1.10813,-.07276,-.07367,-.00605,1.07602); c=a*(c*1.28); vec3 x=c*(c+.0245786)-.000090537,y=c*(.983729*c+.4329510)+.238081; return clamp(b*(x/y),0.0,1.0); }
vec3 film(vec3 c,float m){ if(m<.5){ vec3 f=aces(c); return mix(neutral(c*.95),f,smoothstep(.0,.05,lum(c))); } if(m<1.5) return neutral(c);
  if(m<2.5){ vec3 f=aces(c*1.08); float l=lum(f),k=smoothstep(.02,.14,f.r-max(f.g,f.b)*1.15); return clamp(mix(vec3(l)*vec3(.95,.99,1.08),f*vec3(1.12,.92,.9),mix(.24,1.35,k)),0.0,1.0); } vec3 f=aces(c*1.16); return clamp(mix(vec3(lum(f)),f,1.26),0.0,1.0); }
vec3 crt(vec3 c){ if(u_crt.x<.5) return c; float l=dot(c,vec3(.299,.587,.114)), n=max(240.0,floor(u_px.y/max(1.0,floor(u_px.y/240.0+.5)))), f=fract(v_uv.y*n), a_=(f-.5)*mix(3.8,2.2,l), b=exp(-a_*a_), s=mix(1.0-.45*u_crt.y,1.0+.16*u_crt.y,b); if(u_crt.x<1.5) return clamp(c*s,0.0,1.0);
  int t=int(gl_FragCoord.x)%3; vec3 g=t==0?vec3(1.2,.82,.82):t==1?vec3(.82,1.2,.82):vec3(.82,.82,1.2); return clamp(c*s*mix(vec3(1),g,.8*u_crt.y)*mix(1.0,1.16,u_crt.y),0.0,1.0); }
/* The colours of the picture. Blood is the one thing that may shout: its red goes deep and pure, stone, rust and blue shadow turn to ash; fire and the fighters keep theirs. */
vec3 grim(vec3 c,float body,float burn,float k){ float l=lum(c),hi=maxc(c),lo=min(c.r,min(c.g,c.b)),d=hi-lo,sa=d/(hi+1e-4),hue=(c.g-c.b)/(d+1e-5),r=step(hi,c.r);
  float red=r*smoothstep(-.42,-.16,hue)*(1.0-smoothstep(.07,.14,hue))*smoothstep(.31,.74,sa)*smoothstep(.0015,.012,l)*(1.0-smoothstep(.16,.42,l)), fire=max(max(burn,.8*r*smoothstep(.04,.20,l)*smoothstep(.60,.85,sa)*smoothstep(.16,.26,hue)),max(smoothstep(.55,1.5,l),smoothstep(.20,.55,l)*smoothstep(.55,.80,sa))), cold=smoothstep(.0,.5,(c.b-c.r)/(hi+1e-4));
  c=mix(c,l*mix(vec3(1.13,.98,.79),vec3(.90,1.0,1.14),cold),k*(.46+cold*mix(.29,-.05,sat((u_gain.b-u_gain.r)*20.0)))*(1.0-.55*smoothstep(.12,.45,(c.g-max(c.r,c.b))/(hi+1e-4)))*(1.0-red)*(1.0-fire)*(1.0-.88*body));
  return mix(c,vec3(c.r*mix(1.22,.95,smoothstep(.02,.16,l)),c.g*.44,c.b*.38),k*red*(1.0-fire)*mix(.9,.3,body)*mix(1.0,.35,smoothstep(.025,.11,l))); }
/* The torches burn in the world's own picture: how much this pixel looks into one. Their fire keeps a yellow heart and an orange edge. */
float hearth(){ vec3 d=normalize(u_cam*vec3(v_uv*2.0-1.0,1.0)); float k=0.0; for(int i=0;i<u_fires;i++){ vec3 p=d*length(u_torch[i]-u_eye)-(u_torch[i]-u_eye); k=max(k,(1.0-smoothstep(.05,.20,dot(p.xz,p.xz)))*smoothstep(-.60,-.35,p.y)*(1.0-smoothstep(1.0,1.6,p.y))); } return k; }
/* A fighter in front of something: x how much of him covers this pixel, y the cold edge light that lifts his outline from the wall. */
vec2 figure(){ vec2 f=(v_uv+u_jit)*u_in-.5,w=fract(f); ivec2 b=ivec2(floor(f)),top=ivec2(u_in)-1; vec4 m,z; for(int i=0;i<4;i++){ float v=texelFetch(u_v,clamp(b+ivec2(i&1,i>>1),ivec2(0),top),0).w; m[i]=step(1.6,v)*step(v,2.4); }
  float on=mix(mix(m.x,m.y,w.x),mix(m.z,m.w,w.x),w.y); if(on<=0.0) return vec2(0); for(int i=0;i<4;i++) z[i]=texelFetch(u_z,clamp(b+ivec2(i&1,i>>1),ivec2(0),top),0).r; float zf=0.0,n=0.0; for(int i=0;i<4;i++) if(m[i]>.5){ zf+=z[i]; n++; } zf/=n;
  float R=u_in.y*clamp(.016/max(zf,1.0)*1.6,.0022,.0075),e=0.0,W=0.0,L=0.0; for(int i=0;i<12;i++){ float a=(float(i)+.5)*.5236; vec2 o=vec2(cos(a),sin(a)); float t=texelFetch(u_z,clamp(ivec2(f+.5+o*R*(i%2==0?1.0:.6)),ivec2(0),top),0).r,g=.55+.45*o.y; if(t<=0.0) t=60.0; float k=g*smoothstep(.25,.8,t-zf); e+=k; W+=g; L+=k*lum(textureLod(u_s,(f+.5+o*R*1.6)/u_in,0.0).rgb); } return vec2(on,on*on*sat(e/W*1.9)*.38*(1.0-smoothstep(.8,2.5,L/max(e,1e-4)/(lum(textureLod(u_s,v_uv,0.0).rgb)+.004)))); }      /* black leather before a black wall needs it, before a lit wall it is a cut-out's edge */
/* What a camera does. focus: from where it is sharp, blur in pixels, up to where, share of the frame time the shutter is open. */
float blur(float z){ return min(max(max(u_focus.x-z,z-u_focus.z),0.0)/max(z,.5)*u_focus.y*2.4,u_focus.y); }
/* Who fights, what is torn off them and the blood in the air are what one looks at: never soft, wherever they fly. drops: how much of a pixel the blood covers. */
bool keen(ivec2 q){ float v=texelFetch(u_v,q,0).w; return v>1.5&&v<3.6; }
float drops(vec2 q){ return textureLod(u_fluid,q,0.0).g; }
bool outline(vec2 q){ vec4 g=textureGather(u_v,q,3); return any(lessThan(abs(g-2.55),vec4(1.05))); }      /* the last pixel of an outline is half theirs */
/* The nearest thing in the pixels round here: the last pixel of an outline has the wall's depth and half of the fighter's light. */
float nearest(vec2 q,float e){ float n=60.0; for(int i=0;i<4;i++){ vec4 g=textureGather(u_z,q+(vec2(i&1,i>>1)*2.0-1.0)*e/u_in); g=mix(g,vec4(60),lessThanEqual(g,vec4(0))); n=min(n,min(min(g.x,g.y),min(g.z,g.w))); } return n; }
/* q: a pixel of the window. Depth and motion come from the world's picture. */
ivec2 small(vec2 q){ return clamp(ivec2(q*u_in/u_px),ivec2(0),ivec2(u_in)-1); }
bool camera(ivec2 p,inout vec3 c){ vec4 t0=texelFetch(u_busy,p/TILE,0); float least=max(1.2,u_px.y/1080.0); if(u_focus.y<=0.0&&t0.x<least) return false;      /* t0: the longest trail around here, and how much they differ */
  vec2 f=vec2(p)+.5; ivec2 s_=small(f); float z=texelFetch(u_z,s_,0).r; if(z<=0.0) z=60.0; vec2 mv=smear(s_,z),mo=mv; if(t0.y>1.0) for(int i=0;i<12;i++){ float a=float(i)*2.3999632; vec2 q=f+vec2(cos(a),sin(a))*sqrt((float(i)+.5)/12.0)*u_px.y*.012; if(any(lessThan(q,vec2(0)))||any(greaterThanEqual(q,u_px))) continue; ivec2 n=small(q); float t=texelFetch(u_z,n,0).r; if(t<=0.0||t>z-.10) continue; vec2 m=smear(n,t); if(dot(m,m)>dot(mv,mv)) mv=m; }
  bool wet=u_focus.y>0.0&&(int(t0.b)&1)!=0; float ml=length(mv), top=u_px.y*.022, r=u_focus.y>0.0?blur(nearest(v_uv,.5)):0.0; if(r>0.0&&outline(v_uv)) r=0.0; if(r>0.0&&wet) r*=1.0-smoothstep(.02,.30,drops(v_uv)); if(ml>top) mv*=top/ml; on_=smoothstep(least,least*2.5,max(r,ml)); if(on_<=0.0) return false; mv*=on_; ml*=on_; r*=on_;      /* it begins at nothing, and the sharpening gives way as far as it has come */
  vec3 S=c; float W=1.0, j=ign(f); int N=int(clamp(max(ml*.7,r*2.2)+3.0,5.0,26.0)); if(wet) N+=N*3/4;      /* the drops take some of them away */
  if(t0.y<=1.0&&r<=0.0){ for(int i=0;i<N;i++){ vec4 t=textureLod(u_s,v_uv+mv*((float(i)+j)/float(N)-.5)/u_px,0.0); if(t.a>.9){ S+=t.rgb; W++; } } c=S/W; return true; }      /* the camera turns: all goes the same way */
  /* What moves in front of this pixel covers it for a share of the time, counted in even steps a pixel apart; what lies behind is blurred by itself. One throw of dice for both left white dots round every pale fighter before a dark wall. */
  vec3 F=vec3(0); float V=0.0; int T=ml<least?0:int(clamp(ml*.8+3.0,5.0,24.0)); for(int i=0;i<T;i++){ vec2 far_=mv*((float(i)+.5)/float(T)-.5), q=v_uv+far_/u_px; float tz=textureLod(u_z,q,0.0).r; if(tz<=0.0) tz=60.0; bool front=tz<=z-.12; if(!front&&r>0.0) continue;
    float w=front?sat(.5*abs(dot(smear(small(q*u_px),tz),normalize(far_+1e-4)))-length(far_)+1.0):1.0; if(w<=0.0) continue; vec4 t=textureLod(u_s,q,0.0); if(t.a<.9) continue; if(front){ F+=min(t.rgb,vec3(24))*w; V+=w; } else { S+=min(t.rgb,vec3(24)); W++; } }
  if(r>0.0){ mo*=min(1.0,length(mv)/max(length(mo),1e-4)); for(int i=0;i<N;i++){ float k=(float(i)+j)/float(N), a=float(i)*2.3999632+j*6.2831853; vec2 o=vec2(cos(a),sin(a))*sqrt(k)*r, q=v_uv+(o+mo*(k-.5))/u_px; vec4 t=textureLod(u_s,q,0.0); if(t.a<.9||keen(small(q*u_px))) continue; float tz=textureLod(u_z,q,0.0).r; if(tz<=0.0) tz=60.0; if(maxc(t.rgb)>2.0*maxc(c)+.01) tz=min(tz,nearest(q,1.0));
    float w=tz>z-.12?1.0:sat(blur(tz)-length(o));      /* what is sharp in front keeps to itself */ if(wet) w*=1.0-sat(drops(q)*4.0); w*=1.0+min(maxc(t.rgb),6.0)*.35*sat(r*.2); S+=min(t.rgb,vec3(24))*w; W+=w; } }
  if(V>0.0){ S=mix(S/W,F/V,V/float(T)); W=1.0; } c=S/W; return true; }
/* What a letter adds to the picture: the console's own pixel, less what the world knows would be there without it. */
vec3 ink(vec3 src){ vec2 f=v_uv*u_in-.5; ivec2 b=ivec2(floor(f)),top=ivec2(u_in)-1; vec3 m=vec3(0); for(int i=0;i<4;i++) m=max(m,texelFetch(u_glow,clamp(b+ivec2(i&1,i>>1),ivec2(0),top),0).rgb); ivec2 q=small(v_uv*u_px); return min(max(src-max(texelFetch(u_small,q,0).rgb-toEnc(texelFetch(u_glow,q,0).rgb),0.0),0.0),toEnc(m)); }
/* Outside the set stands the console's own picture: black, and under the cage a flat red card. rgb: its colour here; where the console drew a sliver
 * of its wall into our gap, the colour beside it. a: how much of this pixel it fills, told by the steady picture: the edge of the depth jumps with every picture; -1: something else of the console's stands here. */
bool melt(vec3 c){ return abs(c.g-c.b)<.022&&(c.r<.055||(c.g>c.r*.17&&c.g<c.r*.31)); }
bool gap(ivec2 p){ return texelFetch(u_z,small(vec2(p)+.5),0).r<=0.0; }
vec4 outside(ivec2 p,vec3 src,vec3 c,bool soft){ vec2 t=(vec2(small(vec2(p)+.5))+.5)/u_in,s=.5/u_in; vec4 a=textureGather(u_z,t-s),b=textureGather(u_z,t+s),lo=min(a,b),hi=max(a,b); if(min(min(lo.x,lo.y),min(lo.z,lo.w))>0.0) return vec4(0);
  bool dark=melt(src),ok=dark&&src.r>.055,deep=max(max(hi.x,hi.y),max(hi.z,hi.w))<=0.0; if(deep&&(dark?maxc(abs(c-toLin(src)*.40))<.004+.01*src.r:all(greaterThan(c,toLin(src)*.3-.002)))) return vec4(src,dark?1.0:-1.0); vec3 k=src; ivec2 top=ivec2(u_px)-1;
  for(int i=0;i<40&&!ok;i++){ float n=float(i/4+1); int j=i%4,r=int((n*(1.0+.14*n)*max(1.0,u_px.y/1080.0))); ivec2 q=clamp(p+(j<2?ivec2(j*2-1,0):ivec2(0,j*2-5))*r,ivec2(0),top); if(!gap(q)) continue; vec3 e=texelFetch(u_scene,q,0).rgb; if(!melt(e)) continue; if(e.r>(dark&&j>1?.25:.055)){ k=e; ok=true; } else if(!dark){ k=e; dark=true; } }
  if(!ok&&!dark) return vec4(0); vec3 K=toLin(k)*.40; float D=0.0; int w=int(ceil(max(u_px.y/u_in.y,soft?max(u_focus.y,3.0):1.0))); for(int i=0;i<9;i++) D=max(D,maxc(abs(texelFetch(u_s,clamp(p+ivec2(i%3-1,i/3-1)*w,ivec2(0),top),0).rgb-K))); float e=maxc(abs(c-K))-.01*k.r; return vec4(k,max(sat(1.0-e/max(D,1e-4)),1.0-smoothstep(.004,.012,e))); }
void main(){ ivec2 p=ivec2(v_uv*u_px); vec3 src=texelFetch(u_scene,p,0).rgb; vec4 c=texelFetch(u_s,p,0); if(u_view>0){ o=vec4(c.a>.5?(u_view==2||u_view==4||u_view==5||u_view==6||u_view==9?toEnc(c.rgb):c.rgb):src*.3,1); return; }
  float key=expose(texelFetch(u_exp,ivec2(0),0),u_look.xy); vec3 bl=textureLod(u_bloom,v_uv,0.0).rgb*u_grade.z; vec3 r;
  if(c.a<.5){ o=vec4(crt(src),1); return; }
  vec3 h=c.rgb,was=h; camera(p,was); float soft=on_; if(soft<1.0&&u_set.y>.01){
    /* Replicate the border. texelFetch ignores the sampler wrap mode. */
    ivec2 top=textureSize(u_s,0)-1;
    vec3 a=texelFetch(u_s,min(p+ivec2(1,0),top),0).rgb,b=texelFetch(u_s,max(p-ivec2(1,0),ivec2(0)),0).rgb;
    vec3 d=texelFetch(u_s,min(p+ivec2(0,1),top),0).rgb,e=texelFetch(u_s,max(p-ivec2(0,1),ivec2(0)),0).rgb;
    vec3 lo=min(h,min(min(a,b),min(d,e))),hi=max(h,max(max(a,b),max(d,e))); vec3 k=h/(1.0+h),s=(a/(1.0+a)+b/(1.0+b)+d/(1.0+d)+e/(1.0+e))*.25; float calm=1.0-.75*smoothstep(.15,.60,maxc(hi-lo)/max(maxc(hi+lo),1e-3)); k=clamp(k+(k-s)*u_set.y*1.5*calm,0.0,.995); h=clamp(k/(1.0-k),lo*.90,hi*1.10);      /* what is rough already is left alone: noise is not detail */
    /* and the relief of stone and cloth, a few pixels wide: the same width of the picture at any size */
    vec2 w=vec2(2.6)*max(1.0,u_px.y/1080.0)/u_px; float m=0.0; for(int i=0;i<8;i++){ float t=float(i)*.7854+.39; m+=log2(max(lum(textureLod(u_s,v_uv+vec2(cos(t),sin(t))*w*(i%2==0?1.0:.55),0.0).rgb),.002)); } h*=exp2(clamp((log2(max(lum(h),.002))-m*.125)*u_set.y*.55*mix(.45,1.0,calm),-.40,.28)); was*=mix(h/max(c.rgb,1e-5),vec3(1),soft); } h=was;
  vec4 card=outside(p,src,soft>.5?h:c.rgb,soft>.5); bool alien=card.a<0.0; if(alien&&u_sticks>0){ vec2 to; if(stick(vec2(p)+.5,to)>=0) alien=u_nhud>0&&letters(v_uv); } card.a=max(card.a,0.0); h=max(h-(toLin(card.rgb)*.40+.004)*card.a,0.0); float burn=0.0,front=0.0; if(u_hasfx!=0){ vec4 f=texelFetch(u_fx,p,0); front=f.a; burn=smoothstep(.004,.08,maxc(f.rgb)); h=h*(1.0-f.a)+f.rgb/key; }      /* fire, sparks, chains (tk_light_effects.inc) stand where the lens is sharp */
  h=(h+bl*(1.0-card.a))*key*u_gain*1.12; vec2 man=figure(); float hot=(1.0-man.x)*smoothstep(.10,.45,maxc(h))*smoothstep(.42,.72,(h.r-h.b)/maxc(h+1e-4)); if(hot>0.0) hot*=hearth(); burn=max(burn,hot); h*=mix(vec3(1),vec3(1.05,.91,.55),hot); if(u_look.w>0.0) h*=1.0-.45*hot*u_look.w; float tall=log2(max(lum(h),.002)),place=clamp(log2(max(lum(textureLod(u_bloom,v_uv,0.0).rgb)*key*3.2,.002)),-8.0,-.3),d=tall-place;
  /* dodge and burn: every thing stands out from its own surroundings, dark corners stay open; the fighters are never burnt down */
  float gore=smoothstep(.05,.45,(h.r-max(h.g,h.b))/(maxc(h)+1e-4)), ev=clamp(d*.30,-.55+.40*gore,.45)*(1.0-smoothstep(-.6,.8,tall))-clamp((place+2.7)*mix(.15,.20,u_look.w),-.18,mix(.30,.06,u_look.w)); ev=mix(ev,max(ev,-.20)+.20*(1.0-smoothstep(-6.5,-3.0,tall)),man.x); h*=exp2(ev*(1.0-burn)); { float l=lum(h)+1e-5; h*=mix((1.06+.30*u_look.w)*l/(l+mix(.0075,.0032,u_look.w)),1.0,max(man.x*.62,gore*.75)); }
  h=grim(h,man.x,burn,u_set.x<.5?1.0:u_set.x<1.5?.6:u_set.x<2.5?1.0:.7); h+=.32*man.y*(vec3(.046,.060,.076)+h*.5)*(1.0-smoothstep(.06,.28,lum(h)))*(1.0-smoothstep(.45,.80,1.0-min(h.r,min(h.g,h.b))/(maxc(h)+1e-4)));
  /* Keep the original dark sets under all film curves. Preserve fire and foreground effects. */
  h*=mix(mix(.62,.78,man.x),1.0,burn);
  h*=pow(u_show,2.2); vec2 q=(v_uv-.5)*2.0; h*=mix(1.0,1.0/(1.0+dot(q,q)*.28),min(u_set.z,1.25)); r=toEnc(film(h,u_set.x)); float l=dot(r,vec3(.299,.587,.114)); r=mix(vec3(l),r,u_grade.x); r=mix(r,r*r*(3.0-2.0*r),u_grade.y+.10*(1.0-man.x));
  uint s=seedAt(p,31u); float g=(rnd(s)+rnd(s)-1.0); r+=(g*u_set.w*(.35+.65*(1.0-l))*.045+(rnd(s)-.5)/255.0)*(1.0-card.a); float stay=1.0; if((alien||card.a>0.0)&&u_edge_card==0){ float n=0.0,in_=0.0; for(int i=0;i<16;i++){ float t=float(i)*2.3999632; vec2 q=v_uv+vec2(cos(t),sin(t))*(2.0+float(i)*.55)*max(1.0,u_px.y/1080.0)/u_px; float z=texelFetch(u_z,small(q*u_px),0).r; if(z>0.0){ n++; in_+=inside(wp(q,z)); } } if(n>0.0) stay=in_/n; }      /* a sliver of the console's wall past ours goes out with ours */
  if(card.a>0.0) r=toEnc(toLin(r)+toLin(card.rgb)*card.a*(1.0-front)*stay);
  if(u_edge_card!=0){ float z=texelFetch(u_z,small(vec2(p)+.5),0).r; float dim=1.0; if(z<=0.0){ vec3 d=u_cam*vec3(v_uv*2.0-1.0,1.0); if(d.y<-1e-3&&-u_eye.y/d.y<16.0) dim=under(u_eye-d*(u_eye.y/d.y),vec3(0,1,0)); } float in_=z>0.0?inside(wp(v_uv,z)):alien?1.0:0.0; vec3 red=toLin(vec3(.792,.192,.192)*max(1.0-2.0*v_uv.y,0.0)*u_show)*dim; if(dim<1.0) r=toEnc(toLin(r)*mix(1.0,dim,(1.0-man.x)*(1.0-front))); r=toEnc(max(toLin(r),red*(1.0-in_)*(1.0-man.x)*(1.0-front)+toLin(r)*in_)); }      /* under the cage lies red, not black: its floor goes out into that. 1998 had the fighters' dark patches on it too */
  if(u_crt.z!=1.0||u_crt.w!=1.0) r=pow(clamp(r*u_crt.z,0.0,1.0),vec3(u_crt.w)); /* src has it already */ if(alien) r=max(r,src*(1.0-burn)*stay); if(u_nhud>0&&letters(v_uv)) r=texelFetch(u_z,small(vec2(p)+.5),0).r>0.0?r+ink(src):max(r,src); o=vec4(crt(clamp(r,0.0,1.0)),1); })";
