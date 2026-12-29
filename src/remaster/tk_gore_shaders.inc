/* GLSL for tk_gore_render.cpp. 330 core except the compute programs (430).
 * %NAME% stands for the shared block k_name, once per shader. */

static const char k_noise[] = R"(
float h21(vec2 p){ p=fract(p*vec2(123.34,456.21)); p+=dot(p,p+45.32); return fract(p.x*p.y); }
float vnoise(vec2 p){ vec2 i=floor(p),f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(h21(i),h21(i+vec2(1,0)),f.x),mix(h21(i+vec2(0,1)),h21(i+vec2(1,1)),f.x),f.y); }
float fbm(vec2 p){ return .55*vnoise(p)+.3*vnoise(p*2.1+17.0)+.15*vnoise(p*4.3+41.0); }
/* Fire seen from the side, 0..1: threads of burning gas that sway, climb and tear apart. p in metres. */
float tongues(vec2 p,float t){ t=mod(t,61.0); float u=p.x+(vnoise(vec2(p.x*4.0+3.0,p.y*2.0-t*2.6))-.5)*.16+(vnoise(vec2(p.x*11.0+9.0,p.y*5.5-t*5.2))-.5)*.05, m=fbm(vec2(u*3.2+5.0,p.y*1.5-t*2.3));
  float a=1.0-abs(2.0*vnoise(vec2(u*15.0,p.y*3.1-t*6.0))-1.0), b=1.0-abs(2.0*vnoise(vec2(u*31.0+7.0,p.y*6.6-t*9.5))-1.0), c=1.0-abs(2.0*vnoise(vec2(u*63.0+3.0,p.y*14.0-t*14.0))-1.0);
  return smoothstep(.44,1.02,(a*.52+b*.31+c*.17)*(.35+1.25*m)); }
)";

/* Embers climb out of a burning body. d: the view ray, one metre deep. */
static const char k_embers[] = R"(
uniform vec4 u_fire; uniform float u_now;
vec3 embers(vec3 eye,vec3 d,float sz,float px){ vec3 L=vec3(0); if(u_fire.w<.01) return L; float dd=dot(d,d), on=min(1.0,u_fire.w*5.0);
  for(int k=0;k<26;k++){ float q=float(k)*3.7, c=u_now*(.30+.34*h21(vec2(q,1.0)))+h21(vec2(q,2.0)), ph=fract(c), n=floor(c), a=h21(vec2(n+3.0,q))*6.2832; vec2 h=vec2(h21(vec2(q,n)),h21(vec2(n,q)))-.5;
    vec3 e=u_fire.xyz+vec3(h.x*1.2+(h.x*1.1+sin(ph*8.0+a)*.12)*ph,.05+ph*(1.9+1.4*h.y),h.y*1.2+(h.y*1.1+cos(ph*6.5+a)*.12)*ph)-eye; float z=dot(e,d)/dd; if(z<.2||z>sz) continue; float R=max(.0038+.0030*h21(vec2(q,9.0)),z*px*.8), r=length(d*z-e)/R; if(r>3.0) continue;
    L+=mix(vec3(1.0,.42,.09),vec3(1.0,.13,.02),ph)*exp(-r*r)*pow(1.0-ph,1.3)*(.6+.4*sin(u_now*23.0+a*9.0))*on; }
  return L; }
)";

/* --- light ----------------------------------------------------------------
 * The game's picture has its light painted in. These are the arena's lamps as
 * the path traced picture uses them, but only as shares: `level` reads how
 * bright the picture is around a spot, and the lamps say from where. */
static const char k_light[] = R"(
uniform vec4 u_lp[8],u_lc[8],u_ld[8]; uniform vec2 u_lx[8]; uniform int u_ln; uniform vec3 u_amb,u_eye; uniform vec2 u_px,u_scale;
uniform sampler2D u_scene,u_depth,u_show;
float lum(vec3 c){ return dot(c,vec3(.2126,.7152,.0722)); }
vec3 lin(vec3 c){ return pow(max(c,0.0),vec3(2.2)); } vec3 enc(vec3 c){ return pow(max(c,0.0),vec3(1.0/2.2)); }
float shown(){ return texelFetch(u_show,ivec2(0),0).r; }          /* 0 when the game fades the arena to black */
vec3 bodies(){ return texelFetch(u_show,ivec2(1,0),0).rgb; }       /* the light the fighters are painted with: brighter than any floor */
/* r: reach in shares of the picture's height. The result is what a white wall would show, over .22. */
vec3 level(vec2 uv,float r){ vec3 s=vec3(0); float w=1e-3,k;
  for(int i=0;i<12;i++){ float a=float(i)*2.39996,q=r*sqrt((float(i)+.5)/12.0); vec2 p=uv+vec2(cos(a)*u_px.y/u_px.x,sin(a))*q;
    if(any(lessThan(p,vec2(0)))||any(greaterThan(p,vec2(1)))||(k=textureLod(u_depth,p,0.0).r)<1.0||k>2e4) continue; s+=min(lin(textureLod(u_scene,p,0.0).rgb),vec3(.5)); w+=1.0; }
  s/=w; float show=shown(); return max(mix(vec3(lum(s)),s,.55)*1.3,vec3(.020)*show)/.22; }
/* The floors end in black, painted so. What lies there goes dark with them, or it hangs in nothing. Measured against the floor round the fighters: a kill move dims all of it.
 * Not with Path Tracing: there the floor has a light of its own, and inside() in tk_light_shaders.inc knows where the set ends. */
float dusk(vec4 c){ if(c.w<=.05) return 1.0; vec2 uv=c.xy/c.w*.5+.5; float r=.11*u_scale.y/c.w,s=0.0,w=0.0,k,show=shown();      /* a hand's width: the lit floor further in must not reach it */
  for(int i=0;i<8;i++){ float a=float(i)*2.39996,q=r*sqrt((float(i)+.5)/8.0); vec2 p=uv+vec2(cos(a)*u_px.y/u_px.x,sin(a))*q;
    p=clamp(p,0.0,1.0); if((k=textureLod(u_depth,p,0.0).r)<1.0||k>2e4) continue; s+=min(lum(lin(textureLod(u_scene,p,0.0).rgb)),.05); w+=1.0; }
  float floor_=clamp(texelFetch(u_show,ivec2(2,0),0).r/max(show*show,.05),.0010,.0160); return w<.5?0.0:smoothstep(.04,.34,s/w/max(show*show,.05)/floor_); }
void lamps(vec3 N,vec3 P,float rough,vec3 wrap,out vec3 soft,out vec3 glint,out vec3 through){
  vec3 V=normalize(u_eye-P); float nv=max(dot(N,V),.03), sum=lum(u_amb)+1e-5; vec3 am=mix(vec3(lum(u_amb)),u_amb,.35); soft=am*(.62+.38*N.y); glint=vec3(0); through=am*.35;
  for(int i=0;i<u_ln;i++){ vec3 l=u_lp[i].xyz-P; float r2=dot(l,l), r=sqrt(r2); l/=max(r,1e-3); float far=clamp(1.0-pow(r/u_lc[i].w,4.0),0.0,1.0);
    float f=far*far/(r2+u_lp[i].w*u_lp[i].w); if(u_lx[i].x>-1.0) f*=smoothstep(u_lx[i].x,u_lx[i].y,dot(-l,u_ld[i].xyz)); vec3 c=u_lc[i].rgb*f; c=mix(vec3(lum(c)),c,.35); sum+=lum(c);
    float nl=dot(N,l); vec3 k=clamp((vec3(nl)+wrap)/(1.0+wrap),0.0,1.0); soft+=c*k; through+=c*clamp(.25-.75*nl,0.0,1.0); if(nl<=0.0) continue;
    float a0=max(rough*rough,.003), a=min(1.0,a0+u_lp[i].w/(3.0*max(r,.05))), a2=a*a; vec3 h=normalize(l+V); float nh=clamp(dot(N,h),0.0,1.0),vh=clamp(dot(V,h),0.0,1.0),q=nh*nh*(a2-1.0)+1.0,g=a0*.5;
    glint+=c*nl*(a2/(q*q))*(.04+.96*pow(1.0-vh,5.0))*.25/((nl*(1.0-g)+g)*(nv*(1.0-g)+g)); }
  soft/=sum; glint=min(glint/sum,vec3(5.0)); through/=sum; }
)";

/* What every solid surface writes: ready lit, or as a G-buffer for the traced
 * picture (u_pass 1): normal | occlusion, wetness, roughness | colour | depth |
 * movement since the last picture. */
static const char k_flesh[] = R"(
/* What a torn piece is wrapped in: pale threads and skins of tissue first, then blood that fills the folds, thin and crimson on a ridge, black where
 * it stands. o: place on the piece, some 6 units a hand's width, fold: 0 on a ridge .. 1 deep in, bare: how much stays clean, web: how much tissue.
 * Leaves the smooth normal S where the blood is deep. */
float vn3(vec3 p){ float k=floor(p.z), f=p.z-k; f=f*f*(3.0-2.0*f); return mix(vnoise(p.xy+k*vec2(37.1,17.3)),vnoise(p.xy+(k+1.0)*vec2(37.1,17.3)),f); }
void slime(vec3 o,vec3 P,float fold,float bare,float web,float wet,vec3 S,inout vec3 alb,inout vec3 N,inout float rough){
  vec3 w=o+(vec3(vn3(o*1.7+3.0),vn3(o*1.7+17.0),vn3(o*1.7+29.0))-.5)*1.6; float a=1.0-abs(2.0*vn3(w*vec3(1.5,1.1,3.3))-1.0), b=1.0-abs(2.0*vn3(w*vec3(4.3,2.1,1.7)+31.0)-1.0), th=max(smoothstep(.87,.98,a),smoothstep(.91,.985,b)*.8)*smoothstep(.40,.62,vn3(o*.8+50.0));
  float veil=smoothstep(.50,.75,vn3(o*1.3+80.0))*.20; alb=mix(alb,vec3(.56,.30,.19),web*max(th*.50,veil*.5)*(1.0-.6*fold)); rough=mix(rough,.16,web*th*.7);
  float run=vn3(o*.95+11.0)*.58+vn3(w*2.3+23.0)*.34+vn3(o*6.1+5.0)*.08+fold*.42, e=.35+bare*.36, cov=smoothstep(e,e+.030,run), deep=smoothstep(e+.06,e+.36,run+.10*fold), h=cov*(1.0-.75*(1.0-smoothstep(e,e+.16,run)))*.0022;
  vec3 A=cross(dFdy(P),N), C=cross(N,dFdx(P)); float d=dot(dFdx(P),A); vec3 g=(dFdx(h)*A+dFdy(h)*C)/(abs(d)>1e-12?d:1e-12); g*=min(1.0,1.2/max(length(g),1e-4)); vec3 film=normalize(mix(N,S,.50+.42*deep)-g);
  N=normalize(mix(N,film,cov)); alb=mix(alb,mix(alb*vec3(.80,.055,.042)+vec3(.150,.0022,.0018),vec3(.050,.0009,.0009),deep),cov*.96); rough=mix(rough,mix(.34,.055,wet),cov); }
/* Meat out of a fire: it roasts brown and greasy, chars in patches from the ridges in, and splits over the red inside. cook: 0 raw .. 1 coal. */
void sear(float cook,vec3 o,float fold,bool hard,inout vec3 alb,inout float rough,inout float wet,inout float ao){ if(cook<=.01) return;
  float q=vn3(o*1.7+7.0)*.62+vn3(o*5.9+19.0)*.38, grit=vn3(o*17.0+3.0), br=smoothstep(.10,.42,cook*1.5+(q-.5)*.9), bl=smoothstep(.46,.66,cook*1.05+(q-.5)*1.1-fold*.18+(grit-.5)*.12);
  vec3 brown=hard?vec3(.20,.085,.030)*(.5+q):vec3(.150,.026,.0095)*(.45+1.2*grit), coal=vec3(.0070,.0055,.0050)+vec3(.020,.017,.015)*pow(grit,4.0);
  float c=1.0-abs(2.0*vn3(o*1.15+40.0)-1.0), split=hard?0.0:smoothstep(.82,.94,c+.05*grit)*bl, fat=(1.0-bl)*br;
  alb=mix(mix(alb,brown,br*.72),coal,bl*.96); alb=mix(alb,vec3(.190,.0090,.0055)*(.5+grit),split*.95); rough=mix(mix(rough,.24,fat*.7),.92,bl); rough=mix(rough,.12,split); wet*=1.0-bl*(1.0-split); ao*=1.0-.80*bl*(1.0-split); }
/* What lies in a puddle stands in blood up to an uneven line. */
float sunk(vec3 P,float ground){ return ground<-50.0?0.0:1.0-smoothstep(.004,.034,P.y-ground-.020*(vn3(P*42.0)-.35)-.012*(vn3(P*130.0)-.5)); }
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1; layout(location=2) out vec4 o2; layout(location=3) out vec4 o3; layout(location=4) out vec4 o4;
uniform float u_pass; uniform mat3 u_view; uniform vec2 u_jit;
vec3 shade(vec3 alb,vec3 N,float rough,float ao,float wet,vec3 wrap,vec3 P,vec3 lev){
  vec3 s,g,t; lamps(N,P,rough,wrap,s,g,t); vec3 V=normalize(u_eye-P), R=reflect(-V,N), rv=u_view*R; float nv=clamp(dot(N,V),0.0,1.0), F=.04+.96*pow(1.0-nv,5.0);
  vec2 uv=clamp(gl_FragCoord.xy/u_px+rv.xy*vec2(.10*u_px.y/u_px.x,.14),.002,.998); vec3 env=mix(vec3(.10)*lev*(.55+.45*R.y),lin(texture(u_scene,uv).rgb),.6);
  float dark=mix(1.0,ao,.75); return alb*s*ao*lev+(g*.9*lev*dark+env*F*(1.0-rough*.75)*dark)*mix(.45,1.0,wet); }
/* A lamp seen in the wet, as wide as a pixel can show it. */
float gloss(vec3 N,vec3 P,float rough){ vec3 s,g,t; lamps(N,P,rough,vec3(.1),s,g,t); return smoothstep(.9,4.2,lum(g)); }
void solid(vec3 alb,vec3 N,float rough,float ao,float wet,vec3 wrap,vec3 P,float z,vec3 lev,vec4 now,vec4 was){
  o0=vec4(N*.5+.5,1.0); o3=vec4(z); o4=vec4((now.xy/now.w-was.xy/was.w)*.5-u_jit,0.0,1.0);
  if(u_pass>.5){ alb=min(alb*vec3(1.42,.98,.92)+vec3(.58,.46,.42)*gloss(N,P,max(rough,.16))*wet*ao,vec3(1));      /* raw flesh is dark and wet, not pink: the lamps' own shine makes it bright */ o1=vec4(ao,wet,rough,1.0); o2=vec4(enc(alb),1.0); return; }
  o1=vec4(0); o2=vec4(enc(shade(alb,N,rough,ao,wet,wrap,P,lev)),1.0); }
)";

/* --- marks into an atlas ------------------------------------------------- */
/* r: millimetres of blood. a: how thick the spatter lies round it that no atlas
 * can hold, g b: the way that spatter flew, weighted by a. */
static const char k_stamp_vs[] = R"(#version 330 core
layout(location=0) in vec2 a_c; layout(location=1) in vec4 a_m; layout(location=2) in vec4 a_i; layout(location=3) in vec4 a_clip;
uniform float u_size; out vec2 v_p; flat out vec4 v_i; flat out vec4 v_clip; out vec2 v_px; flat out float v_rpx; flat out vec2 v_dir; flat out vec2 v_e;
void main(){ vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1)*2.0-1.0; bool drop=a_i.z<1.5; v_e=drop?vec2((a_i.w+3.6)/a_i.w,3.4):vec2(1.75); q*=v_e;
  v_p=q; v_i=a_i; v_clip=a_clip; v_px=a_c+a_m.xy*q.x+a_m.zw*q.y; v_rpx=length(a_m.zw); v_dir=normalize(a_m.xy+vec2(1e-6,0));
  gl_Position=vec4(v_px/u_size*2.0-1.0,0,1); })";
static const char k_stamp_fs[] = R"(#version 330 core
in vec2 v_p; flat in vec4 v_i; flat in vec4 v_clip; in vec2 v_px; flat in float v_rpx; flat in vec2 v_dir; flat in vec2 v_e; out vec4 o; uniform float u_when;      /* > 0: on a body, green is the moment it came, a little wider than the mark so that no rim looks old */
%NOISE%
float blob(vec2 d,float R){ return 1.0-smoothstep(R*.65,R,length(d)); }
void main(){
  if(any(lessThan(v_px,v_clip.xy))||any(greaterThan(v_px,v_clip.zw))) discard;
  float seed=v_i.y, kind=v_i.z, wall=u_when>0.0?0.0:1.0, st=v_i.w; vec2 p=v_p; float t=0.0, den=0.0, soft=clamp(1.2/max(v_rpx,.5),.05,.6);
  vec2 sp=vec2(p.x*st,p.y);                       /* round space, tail along +x */
  if(kind<1.5||(kind>3.5&&kind<4.5)){
    float big=smoothstep(3.0,16.0,v_rpx);
    if(kind>3.5&&abs(st-1.3)<.004){               /* what hangs at the end of a run: a neck above, the weight below */
      float s=mix(1.05,1.75,wall), x=sp.x/s, w=x>.15?sqrt(max(0.0,1.0-pow((x-.15)/.95,2.0))):mix(1.0,.34,(1.0-smoothstep(-1.5,.15,x))); t=(1.0-smoothstep(w-soft,w+soft*.6,abs(p.y)/s*1.25))*step(x,1.1)*smoothstep(-1.75,-1.1,x)*mix(.7,1.55,smoothstep(-1.0,.5,x));
    } else if(st<1.55){                                  /* came straight down: scalloped rim, fine rays, a crown of flecks */
      float r=length(p); vec2 u=p/max(r,1e-3); float edge=.70+.40*(vnoise(u*1.2+seed)-.5)+.20*(vnoise(u*2.9+seed*1.7)-.5)+.10*(vnoise(u*7.3+seed*2.3)-.5);
      float ray=(pow(vnoise(u*4.1+seed*.71),4.0)*1.35+pow(vnoise(u*8.7+seed*1.3),5.0)*1.25)*big*smoothstep(.3,.8,r), body=1.0-smoothstep(edge-soft,edge+soft*.6,r-ray);
      float rim=smoothstep(edge-.34,edge-.05,r)*body; t=body*(.50+.62*rim+.55*(vnoise(sp*2.7+seed)-.35));
      vec2 g=floor(sp*3.4+seed), c=fract(sp*3.4+seed)-.5; float h=h21(g+seed*.013), fr=.06+.20*pow(h21(g+5.3),2.0); if(v_rpx>5.0&&h>.50+.20*r&&r<2.3) t=max(t,.7*blob(c-(vec2(h21(g+3.7),h21(g+9.1))-.5)*.5,fr));
    } else {                                      /* came in low: a round heel, a tail, what the tail throws off */
      float L=.78+.46*h21(vec2(seed,4.1)), x=(p.x+.30)/L, y=p.y+.42*(vnoise(vec2(x*1.4+seed,2.0))-.5)*smoothstep(-.3,1.2,x), k=clamp((x+.42)/1.42,0.0,1.0);
      float w=x<-.42?sqrt(max(0.0,1.0-(x+.42)*(x+.42)/.3364)):mix(1.0,.06,pow(k,.50+.75*h21(vec2(seed,9.3)))); w*=.62*(.80+.40*vnoise(vec2(x*1.9*st+seed,p.y>0.0?3.0:8.0)));
      if(big>.0){ float f=vnoise(vec2(p.y*5.0+seed,1.7)); w=max(w,step(-.42,x)*.62*big*smoothstep(.55,.95,f)*(1.0-smoothstep(.2,.35+.6*f,x))); }
      t=(1.0-smoothstep(w-soft,w+soft*.6,abs(y)))*(1.0-smoothstep(.90,1.0,x))*step(-1.0,x); t*=.55+.55*smoothstep(-1.0,-.1,x)+.35*(vnoise(sp*2.1+seed)-.5);
      for(int i=0;i<4;i++){ float f=float(i); if(h21(vec2(seed+f,6.6))<.35) continue; vec2 d=vec2((x-1.10-.26*f-.20*h21(vec2(seed,f+1.0)))*L*st*.6,p.y-(h21(vec2(seed+3.0,f))-.5)*(.25+.35*f)); t=max(t,.75*blob(d,(.27-.045*f)*(.35+.65*h21(vec2(f,seed))))); }
    }
    if(kind<1.5){ vec2 q=vec2((p.x*st-.70*(st-1.0)-.35)/(1.35+.45*st),p.y/1.45), e=abs(p)/v_e; den=(.035+.115*h21(vec2(seed,12.0)))*smoothstep(1.6,9.0,v_rpx)*exp(-dot(q,q)*.9)*(1.0-smoothstep(.70,1.0,max(e.x,e.y))); }
  } else if(kind<2.5){                            /* sole or palm: heel, waist, ball */
    float side=mod(seed,2.0)<1.0?1.0:-1.0; vec2 q=vec2(p.x,p.y*side);
    float heel=length((q-vec2(-.62,.0))/vec2(.34,.36)), ball=length((q-vec2(.42,.03))/vec2(.55,.46)), mid=length((q-vec2(-.12,.12))/vec2(.5,.2));
    float d=min(min(heel,ball),mid); float tread=.55+.45*step(.38,fract(q.x*5.5));
    t=(1.0-smoothstep(.86,1.0,d))*tread*(.45+.75*fbm(sp*5.0+seed));
  } else if(kind<3.5){                            /* smear: parallel bristle lines */
    float x=p.x, to=.38+.62*vnoise(vec2(p.y*6.0+seed,x>0.0?2.0:9.0)), env=(1.0-smoothstep(to,to+.22,abs(x)))*(1.0-smoothstep(.50,.95,abs(p.y)+.30*(vnoise(vec2(x*2.3+seed,p.y>0.0?4.0:7.0))-.3)));
    float l=fbm(vec2(x*1.2*st+seed,p.y*9.0+seed)); t=env*smoothstep(.28,.75,l)*.9;
  } else {                                        /* a piece of a thread that runs: ends cross-fade with the next */
    float w=(.74+.36*(vnoise(vec2(p.x*.7+seed,p.y>0.0?1.0:6.0))-.5))*mix(1.0,1.5,wall); t=(1.0-smoothstep(w-soft*.8,w+soft*.5,abs(p.y)))*(1.0-smoothstep(.80,1.0,abs(p.x)))*(.72+.42*smoothstep(.2,.8,abs(p.y)/mix(1.0,1.5,wall)));
  }
  float mm=clamp(v_i.x*t,0.0,1.0); if(u_when>0.0){ if(mm<=.0012&&den<=.008&&(kind>3.5&&kind<4.5?abs(p.y)>1.6||abs(p.x)>1.25:length(p)>1.3)) discard; o=vec4(mm,u_when,0.0,den); return; }
  if(mm<=.0012&&den<=.002) discard;
  o=vec4(mm,(v_dir*.5+.5)*den,den);
})";

/* --- wet surfaces over the frame ----------------------------------------- */
static const char k_arena_vs[] = R"(#version 330 core
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_n; layout(location=2) in vec2 a_uv; layout(location=3) in vec2 a_f; layout(location=4) in float a_m; layout(location=5) in float a_o; layout(location=6) in float a_part;
uniform mat4 u_vp; uniform uint u_gone[2]; out vec3 v_w; out vec3 v_n; out vec2 v_uv; out vec2 v_f; flat out float v_m; flat out float v_o; out float v_z;
void main(){ gl_Position=u_vp*vec4(a_p,1); v_w=a_p; v_n=a_n; v_uv=a_uv; v_f=a_f; v_m=a_m; v_o=a_o; v_z=gl_Position.w; uint p=uint(a_part+.5); if(p<64u&&(u_gone[p>>5]>>(p&31u)&1u)!=0u) gl_Position=vec4(0,0,-2,1); })";
static const char k_arena_fs[] = R"(#version 330 core
in vec3 v_w; in vec3 v_n; in vec2 v_uv; in vec2 v_f; flat in float v_m; in float v_z;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1; layout(location=2) out vec4 o2; layout(location=3) out vec4 o3; layout(location=4) out vec4 o4;
uniform sampler2D u_atlas,u_film,u_depth,u_where; uniform vec2 u_org; uniform float u_size,u_perm,u_flow_time;
%NOISE%
/* Spatter finer than any atlas: as many drops of three sizes as the field asks
 * for, each drawn along the way it flew. m, px: metres. xy slope, z millimetres. */
vec4 spatter(vec2 m,float den,vec2 dir,float st,float px){ vec4 o=vec4(0);
  for(int k=0;k<3;k++){ float s=k==0?.0048:k==1?.0112:.027, rate=min(den*(k==0?1.15:k==1?.60:.20),.92), see=1.0-smoothstep(.30,.85,px/s); o.w=max(o.w,rate*.055*(1.0-see)); if(see<=0.0) continue;
    vec2 c=m/s+float(k)*37.7, b=floor(c-.5); for(int i=0;i<4;i++){ vec2 id=b+vec2(i&1,i>>1); if(h21(id*.7313+float(k)*3.1)>=rate) continue; vec2 j=vec2(h21(id+11.3),h21(id+27.9)), d0=(c-id-.5-(j-.5)*.5)*s, d=vec2(dot(d0,dir),dot(d0,vec2(-dir.y,dir.x)));
      float q=h21(id*1.31+5.7), e=mix(1.0,st,.3+.7*j.y), R=s*(.10+.30*q*q)/pow(e,.35); d.x/=e; d.y*=1.0+.35*smoothstep(0.0,1.0,d.x/R); float l=length(d), cov=clamp((R-l)/max(px,R*.10)+.5,0.0,1.0)*see; if(cov<=0.0) continue; float u=min(l/R,1.0), mm=cov*(.12+.40*q)*(1.12-.55*u*u); if(mm>o.z) o.xyz=vec3(d0/max(length(d0),1e-6)*u*u*.75*see,mm); } }
  return o; }
/* The puddles' cells, smooth over four by four of them. RG wet and dry ml, BA current in chart metres/sec, biased by (0,1). */
vec4 film(vec2 p){ p-=.5; vec2 i=floor(p),f=p-i,g=1.0-f,w0=g*g*g/6.0,w3=f*f*f/6.0,w1=2.0/3.0-f*f*(1.0-.5*f),w2=1.0-w0-w1-w3,a=w0+w1,b=w2+w3,s=i-.5+w1/a,t=i+1.5+w3/b;
  s=(s)/1024.0; t=(t)/1024.0; return (texture(u_film,s)*a.x+texture(u_film,vec2(t.x,s.y))*b.x)*a.y+(texture(u_film,vec2(s.x,t.y))*a.x+texture(u_film,t)*b.x)*b.y; }
/* Liquid pulls together: the cells and what lies round them, so that puddles are bodies and not a camouflage of islands. */
vec4 lake(vec2 p){ return film(p)*.40+(film(p+vec2(1.1,.4))+film(p+vec2(-.4,1.1))+film(p+vec2(-1.1,-.4))+film(p+vec2(.4,-1.1)))*.15; }
/* A rolling crest and the finer streaks carried along with it. Two overlapping
 * intervals keep the surface from stretching apart as the current turns. */
vec2 swell(vec2 p,vec2 v,vec2 dir,float phase){
  vec2 q=(p-v*((fract(phase)-.5)*.36))*7.0+mod(floor(phase),71.0)*vec2(3.73,7.31);
  vec2 s=q*2.8+5.7;
  return vec2(vnoise(q),.5*vnoise(s)+.25*(vnoise(s+dir*.85)+vnoise(s-dir*.85)))-.5;
}
/* The marks' height in millimetres, smooth over four by four texels of the atlas. */
float marks(vec2 uv,float n){ vec2 p=uv*n-.5,i=floor(p),f=p-i,g=1.0-f,w0=g*g*g/6.0,w3=f*f*f/6.0,w1=2.0/3.0-f*f*(1.0-.5*f),w2=1.0-w0-w1-w3,a=w0+w1,b=w2+w3,s=(i-.5+w1/a)/n,t=(i+1.5+w3/b)/n;
  return (texture(u_atlas,s).r*a.x+texture(u_atlas,vec2(t.x,s.y)).r*b.x)*a.y+(texture(u_atlas,vec2(s.x,t.y)).r*a.x+texture(u_atlas,t).r*b.x)*b.y; }
/* to the middle of the nearest cell and of the next */
vec2 cells(vec2 p){ vec2 i=floor(p),f=fract(p); float a=9.0,b=9.0; for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){ vec2 g=vec2(x,y),r=g+vec2(h21(i+g),h21(i+g+17.3))-f; float d=dot(r,r); if(d<a){ b=a; a=d; } else b=min(b,d); } return sqrt(vec2(a,b)); }
/* On a wall what lands heavy lets go: a thread that thins as it falls and ends in a full drop. One in a cell of 31 mm by 360. q: metres, y up;
 * T,B: the chart's axes. xy slope across and down, z millimetres. */
vec3 runs(vec2 q,vec2 m2,vec2 X,vec2 Y,float px){ vec3 o=vec3(0); const float w=.031,H=.36; float cx=floor(q.x/w);
  for(int i=0;i<4;i++){ float c=cx+float(i&1)*(fract(q.x/w)>.5?1.0:-1.0), r0=h21(vec2(c,3.7)), y=q.y/H+r0; vec2 id=vec2(c,floor(y)+float(i>>1)); float a=h21(id*1.37+.5),b=h21(id*2.11+4.3);
    vec2 s=vec2((c+.5+(a-.5)*.7)*w,(id.y+.15+.7*b-r0)*H); float d=s.y-q.y; if(d<-.004||d>.32) continue;
    float h=texture(u_atlas,((m2+X*(s.x-q.x)+Y*d)*u_perm)/u_size).r, L=min(.30,(h-.10)*(.28+.85*a*b)); if(L<.018||d>L+.012) continue;
    float R=.0025+.0030*b, k=clamp(d/L,0.0,1.0), x=q.x-s.x-(vnoise(vec2(q.y*21.0,c))-.5)*.007*smoothstep(0.0,.05,d), e=(d-L)/1.7, wd=max(R*(1.35-.65*k),d>L-.02?sqrt(max(pow(R*1.75,2.0)-e*e,0.0)):0.0); if(d>L) wd=sqrt(max(pow(R*1.75,2.0)-e*e*2.0,0.0));
    float cov=clamp((wd-abs(x))/max(px,2e-4)+.5,0.0,1.0)*min(1.0,wd*3000.0), u=clamp(x/max(wd,1e-4),-1.0,1.0), mm=cov*(.20+.25*b+1.0*exp(-e*e/(R*R*4.0)))*(1.1-.7*u*u); if(mm>o.z) o=vec3(u*.95,d>L-.006?.7*clamp((d-L)/R,-1.0,1.0):0.0,mm); }
  return o; }
void main(){
  float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy-u_org),0).r/512.0;
  if(sz<=.001||abs(sz-v_z)>.035+.022*v_z) discard;          /* the game drew something else here */
  bool rough=v_m>.5&&v_m<1.5, soak=v_m>3.5&&v_m<4.5, bars=v_m>2.5&&v_m<3.5; vec2 wp=abs(v_n.y)>.6?v_w.xz:abs(v_n.x)>.6?v_w.zy:v_w.xy;
  vec2 m2=v_uv/u_perm, mx=dFdx(m2), my=dFdy(m2); float px=max(length(mx),length(my))*.75, md=mx.x*my.y-mx.y*my.x; md=abs(md)>1e-12?md:1e-12;
  vec3 dx=dFdx(v_w),dy=dFdy(v_w); vec2 ux=dFdx(v_uv),uy=dFdy(v_uv); bool falls=abs(v_n.y)<.35&&!bars&&px<.006;
  float soft=.05+px*22.0;
  /* Most of the set is clean, and all below would only find that out: u_where knows (where() in tk_gore_render.cpp). Nearer than px .01 no blood gives no mark, but for the grain of `torn`. */
  vec2 near_=texelFetch(u_where,ivec2(v_uv/u_size*256.0),0).rg; bool wetted=v_f.x>=0.0&&texelFetch(u_where,ivec2(v_f*.25),0).b!=0.0;      /* near_: marks, runs | wetted: the film, as far as it is looked up from here */
  bool plain=px<=.01&&(falls?near_.g:near_.r)==0.0&&!wetted; float nz=fbm(wp*13.0+13.0)*.64-.24; if(plain&&nz>=.50*soft-.02) discard;      /* the rest of it only adds */
  nz=(nz+vnoise(wp*57.0+29.0)*.29+vnoise(wp*240.0)*.07)/.50; if(plain&&-.04-nz<=-soft) discard;
  /* finer than the atlas: rough ground frays every rim, on smooth ground the liquid pulls it round */
  vec2 fray=((vec2(vnoise(wp*70.0),vnoise(wp*70.0+19.0))-.5)*.0050+(vec2(vnoise(wp*230.0+7.0),vnoise(wp*230.0+31.0))-.5)*.0030)*(rough?.60:soak?1.2:.38);
  float n=float(textureSize(u_atlas,0).x), tx=u_size/(u_perm*n); vec2 auv=(v_uv+fray*u_perm)/u_size, e=vec2(1.5/n,0); vec4 a=texture(u_atlas,auv);
  float h=a.r, l_=texture(u_atlas,auv-e.xy).r, r_=texture(u_atlas,auv+e.xy).r, d_=texture(u_atlas,auv-e.yx).r, u_=texture(u_atlas,auv+e.yx).r; vec2 G=vec2(r_-l_,u_-d_)/(3.0*tx);      /* millimetres, and per metre */
  if(px<tx*1.6&&max(max(h,max(l_,r_)),max(d_,u_))>.004){ float k=1.0/n; h=marks(auv,n); G=vec2(marks(auv+vec2(k,0),n)-marks(auv-vec2(k,0),n),marks(auv+vec2(0,k),n)-marks(auv-vec2(0,k),n))/(2.0*tx); }
  /* From here on what a spot does not have is not worked out either: no film no pool, no mark no pits. */
  vec2 bend=vec2(0); vec4 f=vec4(0,0,0,1); if(wetted){ bend=(vec2(vnoise(wp*8.0+5.0),vnoise(wp*8.0+53.0))-.5)*1.6+(vec2(vnoise(wp*23.0+9.0),vnoise(wp*23.0+77.0))-.5)*.34+(vec2(vnoise(wp*71.0),vnoise(wp*71.0+33.0))-.5)*.20;
  f=abs(v_n.y)>.6?lake(v_f+bend):film(v_f+bend); }
  float fresh=f.r+f.g>.0015?clamp(f.r/(f.r+f.g*.55)*1.15-.05,0.0,1.0):1.0;
  /* A mark: its outline as sharp as the picture allows, round shoulders, the middle flatter. What dries leaves most of itself at the rim. */
  float lim=.030, gl=length(G), in_=(h-lim)/max(gl,6.0), cov=clamp(in_/max(px,1e-5)+.5,0.0,1.0), sh=exp(-max(in_,0.0)/(.0010+.0038*min(h,.6))), mark=0.0;
  fresh=mix(clamp(fresh*1.7-.75+min(h,.5)*.9,0.0,1.0),fresh,smoothstep(.03,.12,f.r*.625));      /* a thin mark is dry long before a pool has a skin */
  if(cov>0.0||h>.004){ float body=max(h*1.55*(.78+.44*fbm(wp*62.0)),.10); mark=max(cov*body*(1.0-.62*sh)*mix(.70+1.25*exp(-(in_/.0014-1.0)*(in_/.0014-1.0)),1.0,fresh), smoothstep(.004,.030,h)*h*.55);
  /* a film too thin to flow stays in the pits and is wiped off the peaks */
  float pit=fbm(wp*8.0+41.0)*.42+fbm(wp*34.0+11.0)*.36+vnoise(wp*170.0+5.0)*.22; mark*=mix(smoothstep(.40,.56,pit)*1.5+.05,1.0,smoothstep(.12,.55,h)); }
  vec4 fine=vec4(0); if(a.a>.012){ vec2 way=a.gb/a.a*2.0-1.0; float q=length(way); fine=spatter(m2,a.a*1.25*(.35+1.3*vnoise(wp*19.0+3.0)*(.4+1.2*vnoise(wp*57.0+21.0))),q>.05?way/q:vec2(1,0),1.0+2.4*smoothstep(.35,.95,q),px); }
  /* No haze: a film too thin to hold together tears into patches as thick as blood stands, their share is what the haze would have been. */
  float veil=max(mark*(1.0-smoothstep(.09,.16,mark)),fine.w), torn=smoothstep(-soft,soft,veil/.080-.04-nz);
  mark=max(mark*smoothstep(.09,.16,mark),torn*max(veil,.085)*(1.0-.35*smoothstep(.0,.5,nz)));
  /* A puddle: a sharp shore, a round lip as high as the liquid holds together, flat behind it. shore: metres from it, up: towards the deep */
  float mm=f.r*.625+f.g*.30*smoothstep(.02,.10,f.r+f.g), plim=abs(v_n.y)<.6?(rough?.13:.10):rough?.085:.058, sx=dFdx(mm), sy=dFdy(mm); vec2 up=vec2(sx*my.y-sy*mx.y,sy*mx.x-sx*my.x)/md; float steep=length(up), pool=clamp((mm-plim)/max(steep*px*1.33,1e-4)+.5,0.0,1.0), shore=max(mm-plim,0.0)/max(steep,v_n.y>.8?.3:1.5), on=max(mark*(rough?.85:1.0),fine.z*(rough?.8:1.0)), soaked=v_n.y>.8?smoothstep(plim*.2,plim,mm)*(1.0-smoothstep(.002,.014,on)):0.0; up/=max(steep,1e-5);      /* soaked: too little to stand, k_gore_cs lets it run into joints and cracks */
  float deep=0.0, rill=0.0; if(pool>0.0){ if(v_n.y>.8){ float lie=.55*fbm(wp*2.6+5.0)+.45*fbm(wp*7.5+17.0); deep=min((.12+1.5*mm)*(.15+1.9*lie)+(.70+.35*smoothstep(.12,.45,mm))*smoothstep(.31,.61,lie)*(1.0-exp(-shore/.058)),2.6)*(1.0-.72*exp(-shore/.0075)); }
  else { deep=min(.17+1.5*(mm-plim*.6),2.6)*(1.0-.86*exp(-shore/.0130)); if(abs(v_n.y)<.35&&pool>.01){ vec2 s=vec2(0); for(int i=0;i<2;i++){ vec2 q=wp+vec2(float(i)*.004,0); s[i]=.60*vnoise(vec2(q.x*31.0+1.6*vnoise(q*vec2(9.0,5.0)),q.y*2.3))+.40*vnoise(vec2(q.x*88.0,q.y*5.1+7.0)); } deep*=mix(.30,1.75,smoothstep(.28,.70,s.x)); rill=clamp((s.x-s.y)*2.2,-.7,.7)*pool; } } }      /* down a wall it runs in rills, thin between them */
  float th=max(max(on,soaked*.036), pool*deep);
  if(bars) th*=mix(.35+.65*smoothstep(.38,.60,vnoise(wp*70.0)),1.0,pool);           /* on bare metal it beads: no stripes, not every grate has bars */
  float det=ux.x*uy.y-ux.y*uy.x;
  vec3 T=normalize((dx*uy.y-dy*ux.y)*sign(det)+1e-6), B=normalize((dy*ux.x-dx*uy.x)*sign(det)+1e-6);
  vec3 drip=vec3(0); vec2 X=vec2(0),Y=vec2(0); if(falls){ bool ax=abs(v_n.x)>.6; X=ax?vec2(T.z,B.z):vec2(T.x,B.x); Y=vec2(T.y,B.y); if(near_.g!=0.0) drip=runs(vec2(ax?v_w.z:v_w.x,v_w.y),m2,X,Y,px); th=max(th,drip.z); }
  if(th<.004) discard;
  float wet=pool*mix(.30,1.0,smoothstep(.20,.60,fresh))*(soak?.45:1.0);
  wet=max(wet,max(cov*smoothstep(.03,.18,h)*.94,smoothstep(.08,.24,fine.z)*.80)*(soak?.30:rough?.90:1.0)*smoothstep(.12,.55,fresh));      /* thick blood stays wet */
  wet=max(max(wet,smoothstep(.10,.30,drip.z)*.95),soaked*.85*smoothstep(.15,.6,fresh)*(soak?.45:1.0));
  /* heights: shoulders of the marks, the lip of a pool, slow swell and what floats in it */
  vec2 g=-G*.0011*(1.0-pool)-(gl>1.0?G/gl:vec2(0))*sh*cov*mix(.55,.95,fresh)*(1.0-pool)+fine.xy*step(mark*.75,fine.z)*(1.0-pool)-up*pool*exp(-shore/(v_n.y>.8?.0120:.0070))*.75+X*rill;
  if(wet>0.0){ g+=(vec2(fbm(wp*17.0+3.0),fbm(wp*17.0+31.0))-.5)*mix(rough?.28:.09,.045,pool)*wet; if(pool>0.0) g+=((vec2(vnoise(wp*9.0+3.0),vnoise(wp*9.0+47.0))-.5)*.19+(vec2(vnoise(wp*31.0+3.0),vnoise(wp*31.0+47.0))-.5)*.08)*pool*wet; } if(drip.z>max(mark,fine.z)) g=X*drip.x-Y*drip.y;      /* a thin sheet keeps a memory of the ground: lamps break up in it */
  float bias=mix(rough?.20:soak?.8:.06,0.0,max(pool,smoothstep(.0,.05,soaked))), clot=0.0;
  if(pool>.01&&px<.004){
    /* jelly: dark islands with a skin of their own, more of them the longer it lies */
    float k0=fbm(wp*13.0+61.0)*.62+fbm(wp*47.0+7.0)*.38, at=mix(.47,.57,fresh), k=smoothstep(at,at+.05,k0)*smoothstep(.006,.024,shore)*(1.0-smoothstep(.0022,.0040,px)); clot=k; vec2 cg=vec2(fbm(wp*62.0+vec2(.12,0))-fbm(wp*62.0-vec2(.12,0)),fbm(wp*62.0+vec2(0,.12))-fbm(wp*62.0-vec2(0,.12)));
    g+=cg*1.2*k; g+=vec2(vnoise(wp*47.0+7.0)-.5,vnoise(wp*47.0+77.0)-.5)*k*(1.0-k)*1.6; if(v_n.y>.8) wet*=1.0-.38*k; else bias=mix(bias,.55,k*(1.0-.5*fresh)); th+=k*.7;
    /* froth caught at the shore */
    vec2 c=wp/.0052, id=floor(c); float q=h21(id+3.3), R=.12+.36*pow(h21(id+8.1),2.0); vec2 v=fract(c)-.5-(vec2(h21(id+1.7),h21(id+5.9))-.5)*(1.0-2.0*R)*.9; float l=length(v)/R; if(q>1.0-.55*smoothstep(.56,.68,vnoise(wp*11.0+90.0))*exp(-shore/.016)&&l<1.0){ g+=v/max(length(v),1e-4)*smoothstep(.25,1.0,l)*1.25*fresh; th*=mix(1.0,.35,(1.0-l*l)*fresh); }
    /* dry: a skin, then plates that crack and curl */
    if(fresh<.45){ float dry=(1.0-smoothstep(.12,.45,fresh)); vec2 F=cells(wp*vec2(95.0)+bend*.8); float gap=1.0-smoothstep(.02,.13,F.y-F.x); th*=1.0-.92*gap*dry; g+=(vec2(vnoise(wp*95.0),vnoise(wp*95.0+9.0))-.5)*.55*dry*(1.0-gap); wet*=1.0-.8*dry*gap; }
  }
  vec2 current=f.ba-vec2(0,1); float speed=length(current);
  if(v_n.y>.6&&speed>.025&&pool>.01&&f.r>.03){
    vec2 dir=current/speed; float phase=u_flow_time/.36, blend=smoothstep(0.0,1.0,abs(fract(phase)*2.0-1.0));
    vec2 ripple=mix(swell(m2,current,dir,phase),swell(m2+13.7,current,dir,phase+.5),blend);
    float rush=pool*smoothstep(.025,.62,speed)*smoothstep(.03,.45,f.r);
    g+=rush*(dir*ripple.x*.70+vec2(-dir.y,dir.x)*ripple.y*.48*(1.0-smoothstep(.006,.024,px)));
    wet=mix(wet,.98,rush); clot*=1.0-rush;
    th=mix(th,min(th,.43-.58*ripple.x-.18*ripple.y),rush);   /* thinner ridges catch the light in red */
  }
  vec3 N=normalize(v_n+g.x*T+g.y*B);
  o0=vec4(N*.5+.5,fresh*(1.0-.55*clot)); o1=vec4(min(th,1.6)/1.6, wet, bias, 1.0); o2=o3=o4=vec4(0);
})";

static const char k_skin_vs[] = R"(#version 330 core
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_n; layout(location=2) in float a_part; layout(location=3) in float a_soft;
uniform vec4 u_bend[26]; uniform mat4 u_vp; uniform vec4 u_r[90]; uniform vec4 u_lo[30]; uniform vec4 u_hi[30]; uniform uint u_hidden; uniform vec3 u_eye;
out vec3 v_l; out vec3 v_ln; out vec3 v_nn; flat out float v_bent; out vec3 v_w; out vec3 v_see; out float v_z; flat out int v_part; flat out vec4 v_lo; flat out vec4 v_hi;
void main(){ int i=int(a_part+.5); vec4 h=vec4(a_p,1); v_bent=0.0; if(a_soft>-.5&&u_bend[int(a_soft+.5)].w>.5){ h=u_bend[int(a_soft+.5)]; v_bent=1.0; } vec3 w=vec3(dot(u_r[i*3],h),dot(u_r[i*3+1],h),dot(u_r[i*3+2],h));
  v_nn=vec3(dot(u_r[i*3].xyz,a_n),dot(u_r[i*3+1].xyz,a_n),dot(u_r[i*3+2].xyz,a_n)); v_w=w; vec3 e=u_eye-w; v_see=e.x*u_r[i*3].xyz+e.y*u_r[i*3+1].xyz+e.z*u_r[i*3+2].xyz;
  v_l=a_p; v_ln=a_n; v_part=i; v_lo=u_lo[i]; v_hi=u_hi[i]; gl_Position=((u_hidden>>uint(i))&1u)!=0u?vec4(2,2,2,1):u_vp*vec4(w,1); v_z=gl_Position.w; })";
/* Blood on a fighter, and where a blow opened one: a scrape, a split or a hole
 * with torn lips, a ring of fat, wet muscle and what runs out of it. */
static const char k_skin_fs[] = R"(#version 330 core
in vec3 v_l; in vec3 v_ln; in vec3 v_nn; flat in float v_bent; vec3 v_n; in vec3 v_w; in vec3 v_see; in float v_z; flat in int v_part; flat in vec4 v_lo; flat in vec4 v_hi;
uniform sampler2DArray u_coat,u_col,u_det; uniform vec2 u_org; uniform float u_layer; uniform float u_size;
uniform vec4 u_open[144]; uniform ivec2 u_of[30]; uniform float u_clock; uniform vec4 u_tile[4]; uniform float u_pack; uniform float u_burn,u_now; uniform vec2 u_bath;
%NOISE%
%LIGHT%
%FLESH%
/* Spatter on a body: small balls strewn through its space, cut by the skin. */
vec2 specks(vec3 p,float den,float px,vec3 along){ vec2 o=vec2(0);      /* millimetres, how much of a dome */
  for(int k=0;k<2;k++){ float s=k==0?.0150:.0480, rate=k==0?min(den*1.0,.55):min(den*.9,.32), see=1.0-smoothstep(.30,.85,px/s); if(see<=0.0) continue; vec3 c=p/s*(k==1?1.0-.45*along:vec3(1))+float(k)*23.3, b=floor(c-.5);
    for(int i=0;i<8;i++){ vec3 id=b+vec3(i&1,(i>>1)&1,i>>2); vec2 a=id.xy*1.37+id.z*7.31; float on=rate-h21(a+float(k)*3.1); if(on<=0.0) continue;
      vec3 d=(c-id-.5-(vec3(h21(a+11.3),h21(a+27.9),h21(a+41.1))-.5)*.5)*s; float q=h21(a+5.7), R=s*(k==1?.10+.12*q:.12+.30*q*q), l=length(d);
      float aa=max(px,R*.12), k_=smoothstep(-aa,aa,R-l)*see*(.12+.34*q)*smoothstep(0.0,.035,on)*min(1.0,R/aa);
      o=max(o,vec2(k_,k_*max(0.0,1.0-l*l/(R*R))*R*.65)); } }
  return o; }
vec2 cell(int face,vec3 q){ int i=v_part*6+face; vec2 c=floor(vec2(u_size/14.0,u_size/13.0)); vec2 o=vec2(i%14,i/14)*c;
  int a=face/2; vec2 s=a==0?q.zy:a==1?q.xz:q.xy; return (o+3.0+clamp(s,0.0,1.0)*(c-6.0))/u_size; }
/* millimetres of blood here, smooth over the layer's texels, | when it came, spatter round it */
vec3 blood(vec2 uv){ float n=float(textureSize(u_coat,0).x); vec2 p=uv*n-.5,i=floor(p),f=p-i,g=1.0-f,w0=g*g*g/6.0,w3=f*f*f/6.0,w1=2.0/3.0-f*f*(1.0-.5*f),w2=1.0-w0-w1-w3,a=w0+w1,b=w2+w3,s=(i-.5+w1/a)/n,t=(i+1.5+w3/b)/n; vec2 c=texture(u_coat,vec3(uv,u_layer)).ga;
  float r=(texture(u_coat,vec3(s,u_layer)).r*a.x+texture(u_coat,vec3(t.x,s.y,u_layer)).r*b.x)*a.y+(texture(u_coat,vec3(s.x,t.y,u_layer)).r*a.x+texture(u_coat,vec3(t,u_layer)).r*b.x)*b.y;
  return vec3(r,c.x*(r+c.y),c.y); }     /* an empty face has no say in the age of the other two */
vec3 bump(vec3 P,vec3 N,float h){ vec3 dx=dFdx(P),dy=dFdy(P),a=cross(dy,N),b=cross(N,dx); float d=dot(dx,a); return normalize(max(abs(d),1e-10)*N-sign(d)*(dFdx(h)*a+dFdy(h)*b)); }
/* Charred skin parts into plates like dry mud. To the middle of the nearest plate and of the next. */
vec2 plates(vec2 p){ vec2 i=floor(p),f=fract(p); float a=9.0,b=9.0; for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){ vec2 g=vec2(x,y),r=g+vec2(h21(i+g),h21(i+g+17.3))-f; float d=dot(r,r); if(d<a){ b=a; a=d; } else b=min(b,d); } return sqrt(vec2(a,b)); }
void main(){
  float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy-u_org),0).r/512.0;
  vec3 dwx=dFdx(v_w), dwy=dFdy(v_w), fc=cross(dwx,dwy);
  vec3 vw=u_eye-v_w, viewDir=dot(vw,vw)>1e-12?normalize(vw):vec3(0,0,1);
  vec3 nn0=dot(v_nn,v_nn)>1e-12?normalize(v_nn):viewDir;
  vec3 face=dot(fc,fc)>1e-12?normalize(fc):nn0;
  if(dot(face,viewDir)<0.0) face=-face;
  v_n=v_bent>.5?face:(dot(nn0,face)<0.0?-nn0:nn0);
  v_n=normalize(v_n+viewDir*max(0.0,.06-dot(v_n,viewDir)));
  /* Traced lighting checks the exact surface again after drawing the fighters.
   * The console's unshifted depth can see past their edges on alternate frames. */
  float tol=.05+.02*v_z;
  if(sz<0.0||(sz>.001&&v_z>sz+tol)||(u_pass<.5&&(sz<=.001||sz>v_z+tol))) discard;
  vec3 q=(v_l-v_lo.xyz)/max(v_hi.xyz-v_lo.xyz,vec3(1e-3)), n=normalize(v_ln), w=max(pow(abs(n),vec3(3))-.01,0.0); w/=w.x+w.y+w.z;
  float mat=v_lo.w, coat=v_hi.w;                             /* 4 fabric 5 skin 6 leather 2 metal */
  bool cloth=mat>3.5&&mat<4.5, metal=mat>1.5&&mat<3.5;
  /* Size of a pixel on the limb. Fade the fibres that no longer fit in a pixel. */
  float px=1.5*v_z/(u_scale.y*u_px.y*max(.22,abs(dot(n,normalize(v_see)))));
  float fibre=1.0-smoothstep(.0015,.0050,px), fine=1.0-smoothstep(.0006,.0020,px);
  vec3 ext=v_hi.xyz-v_lo.xyz, along=ext.y>=ext.x&&ext.y>=ext.z?vec3(0,1,0):ext.x>=ext.z?vec3(1,0,0):vec3(0,0,1);      /* the way a limb runs */
  vec3 ct=vec3(0), fray=((vec3(vnoise(v_l.yz*190.0),vnoise(v_l.zx*190.0+7.0),vnoise(v_l.xy*190.0+19.0))-.5)*(cloth?.0022:.0016)*fibre+(vec3(vnoise(v_l.yz*520.0),vnoise(v_l.zx*520.0+7.0),vnoise(v_l.xy*520.0+19.0))-.5)*(cloth?.0010:.0007)*fine)/max(ext,vec3(1e-3)); q+=fray;
  if(w.x>0.0) ct+=w.x*blood(cell(n.x>0.0?0:1,q));
  if(w.y>0.0) ct+=w.y*blood(cell(n.y>0.0?2:3,q));
  if(w.z>0.0) ct+=w.z*blood(cell(n.z>0.0?4:5,q));
  ct.y/=max(ct.x+ct.z,1e-6);
  /* the deepest opening here: metres inside its edge, how deep it goes */
  float in_=-1.0, deep=0.0, wide=1.0, seed=0.0, bleed=0.0; vec2 at=vec2(0); vec2 slant=vec2(0); ivec2 of=u_of[v_part]; float edge=0.0;
  if(!metal) for(int i=of.x;i<of.x+of.y;i++){ vec4 A=u_open[i*3],D=u_open[i*3+1],M=u_open[i*3+2]; vec3 k=v_l-A.xyz; float r=A.w*1.25, far=dot(k,M.xyz);
    { float d=-k.y, u=length(k.xz-M.xz*far), l=.07+.20*h21(vec2(M.w,3.1)), wd=(.0042+.24*min(r,.028))*(1.0-.55*d/l)*(1.0+.7*exp(-(d/l-.92)*(d/l-.92)/.0036)), z=(u+(vnoise(vec2(k.y*46.0,M.w))-.5)*.014)/max(wd,.001); if(d>-.2*r&&d<l&&fract(M.w)>.18&&dot(n,M.xyz)>-.1) bleed=max(bleed,max(0.0,1.0-z*z)*(1.0-smoothstep(l*.94,l,d))); }      /* it bleeds: a thread with a bead at its end */
     if(dot(k,k)>r*r*D.w*D.w*5.0+.0016||far<-1.6*r-.02||dot(n,M.xyz)<.05) continue;
    vec3 y=cross(M.xyz,D.xyz); vec2 m=vec2(dot(k,D.xyz),dot(k,y)), p=m/vec2(r*D.w,r); float s0=floor(M.w), dp=fract(M.w);
    float rag=(fbm(m*150.0+s0)-.5)*.95+(vnoise(m*640.0+s0)-.5)*.30, taper=sqrt(max(.02,1.0-min(p.x*p.x,1.0)));
    float d=D.w>2.6?max(abs(p.y)/taper,abs(p.x)):length(p); float s=(1.0-d+rag*.55)*r*(D.w>2.6?taper:1.0)*smoothstep(.05,.4,dot(n,M.xyz));
    if(s>in_){ in_=s; deep=dp; wide=r; at=m; seed=s0; vec3 e=normalize(v_see); slant=vec2(dot(e,D.xyz),dot(e,y))/max(.25,dot(e,M.xyz)); } }
  /* It runs along the limb in threads that thicken where more comes: a little blood fills only those, the skin between stays clean. */
  float t=ct.x, rise=0.0; if(in_>-.05) t+=.34*exp(min(in_,0.0)/.011)*smoothstep(.10,.45,deep); t+=.42*smoothstep(.05,.80,ct.z); vec2 drops=ct.z>0.0?specks(v_l,ct.z,px,along):vec2(0);
  /* What a kill pours over him covers all of him, wings and back too: single runs at first, in the end only slivers of him are left. */
  float bath=0.0; if(u_bath.x>.01){ vec3 a_=1.0-along; float n=.60*vn3(v_l*(a_*9.0+along*3.0)+float(v_part)*5.1+3.0)+.40*vn3(v_l*(a_*36.0+along*7.0)+17.0), th=mix(.84,.22,u_bath.x); bath=smoothstep(th,th+.14,n); t+=(.30+.55*vn3(v_l*(a_*17.0+along*5.0)+61.0))*bath; }
  float age=max(0.0,u_clock-ct.y*255.0)*.5, fresh=1.0-smoothstep(4.0+6.0*vnoise(v_l.xy*21.0+v_l.z*17.0),40.0+110.0*min(t+drops.x*.4,.8),age);
  fresh=max(max(.15+.85*fresh,bath*u_bath.y),.85*smoothstep(.0,.3,bleed)); float dry=1.0-fresh;
  { vec3 a_=1.0-along, o=v_l*(a_*34.0+along*2.3)+a_*(vec3(vn3(v_l*12.0+5.0),vn3(v_l*12.0+31.0),vn3(v_l*12.0+57.0))-.5)*1.5+float(v_part)*7.3; float lane=smoothstep(.62,.95,1.0-abs(2.0*vn3(o)-1.0))*smoothstep(.20,.46,vn3(v_l*9.0+float(v_part)*3.1)+.30*t), blot=vn3(v_l*21.0+40.0);
    /* Keep the stain and its height in limb space. Estimating height from screen
     * derivatives and differentiating it again made the gloss jump by pixel pairs. */
    float s=max(t/(1.0+2.6*t)-mix((.055+.86*blot)*(1.0-.86*bath),.023,lane),bleed*.34-.05);
    float run=max(t,bleed*.55), aa=clamp(px*12.0,.008,.065);
    float cov=smoothstep(-aa,aa,s)*smoothstep(.0,.035,run), dome=smoothstep(.0,.15,s);
    float ripple=vn3(v_l*mix(vec3(105.0),vec3(38.0),along)), clot=smoothstep(.52,.70,vn3(v_l*48.0+9.0))*smoothstep(.16,.50,run);
    rise=(dome*(.0011+.0006*ripple+.0004*clot)+drops.y)*(cloth?.35:1.0)*(1.0-.6*dry);
    t=cov*(mix(.050,.070+.060*min(run,.7),dome)+.055*clot*dome);
    if(bath>0.0){      /* thin between the runs, with a raised wet bead down the middle */
      float flow=smoothstep(.30,.72,.65*vn3(v_l*(a_*27.0+along*4.5)+83.0)+.35*ripple);
      t=mix(t,t*(.27+.68*flow)+cov*dome*(.004+.060*flow),bath);
      rise+=bath*dome*flow*(cloth?.0004:.0012); }
    if(cloth) t=max(t,smoothstep(.14,.34,run)*.030*exp(min(s,0.0)/.023));      /* cloth drinks it: a dark rim round every mark */
    t*=mix(1.0,.75+.9*(1.0-dome),dry);
    if(dry>.4&&!cloth) t*=1.0-.75*fibre*smoothstep(.62,.72,vnoise(v_l.xy*310.0+v_l.z*270.0)*.6+vnoise(v_l.yz*140.0+v_l.x*120.0)*.4)*smoothstep(.4,.9,dry);
    t=max(t,drops.x*.55);
    if(metal) t*=mix(.55,1.45,smoothstep(.36,.64,vnoise(v_l.xy*90.0+v_l.z*50.0))); }
  /* Take the slope before any neighbour can exit on a dry pixel. */
  vec3 filmN=normalize(mix(v_n,bump(v_w,v_n,rise),.40*(1.0-smoothstep(.002,.009,px))));
  float in_fw=fwidth(in_)+1e-5; vec2 dmx=dFdx(at), dmy=dFdy(at);
  float pre_sink=(in_>-.030&&deep>0.0)?min(.014,.25*wide+.4*deep*wide)*smoothstep(0.0,wide*.55,in_)*smoothstep(.05,.45,deep):0.0;
  float pre_lip=(in_>-.030&&deep>0.0)?(1.0-smoothstep(0.0,.0030,abs(in_+.0010)))*smoothstep(.15,.4,deep):0.0;
  vec3 woundN=bump(v_w,v_n,-pre_sink+pre_lip*.0022);
  vec3 td_x=dot(dwx,dwx)>1e-12?normalize(dwx):vec3(0), td_y=dot(dwy,dwy)>1e-12?normalize(dwy):vec3(0);
  float cut=0.0; vec3 N=v_n; o0=o1=o2=o3=o4=vec4(0);
  if(in_>-.030&&deep>0.0){
    float aa=in_fw, hole=smoothstep(-aa,aa,in_), sink=pre_sink;
    vec2 m=at-slant*sink; vec3 raw=vec3(.21,.014,.010), fat=vec3(.40,.19,.065), skin=vec3(.20,.045,.030); vec4 det=vec4(.5,.5,.35,1); float relief=0.0;
    if(u_pack>.5){ vec2 uv=m/u_tile[1].yz+seed*.137; raw=lin(textureGrad(u_col,vec3(uv,u_tile[1].x),dmx/u_tile[1].yz,dmy/u_tile[1].yz).rgb); raw=mix(vec3(lum(raw)),raw,1.35)*vec3(.66,.42,.40); det=textureGrad(u_det,vec3(uv,u_tile[1].x),dmx/u_tile[1].yz,dmy/u_tile[1].yz); vec2 fv=m/u_tile[2].yz+seed*.071; fat=lin(textureGrad(u_col,vec3(fv,u_tile[2].x),dmx/u_tile[2].yz,dmy/u_tile[2].yz).rgb)*vec3(.62,.44,.30); }
    float rw=max(.0022,px*.9), ring=smoothstep(.0,.0012,in_)*(1.0-smoothstep(rw,rw*2.2,in_+(vnoise(at*420.0+seed)-.5)*.0032))*smoothstep(.40,.62,deep);
    float pool=smoothstep(.42,.70,vnoise(at*170.0+seed*1.3)+.35*smoothstep(.2,1.0,in_/max(wide,.004))-.12)*smoothstep(.2,.5,deep);
    raw*=vec3(1.5,1.0,.95)*mix(.45+1.1*vnoise(at*vec2(110.0,420.0)+seed),1.0,smoothstep(.0012,.0040,px));      /* strands of muscle */
    vec3 alb=mix(raw,fat*1.25,ring*(.45+.45*vnoise(at*95.0+seed))); alb=mix(alb,vec3(.075,.0030,.0026),pool*.85); alb*=mix(1.0,.22,smoothstep(.001,.011,sink));
    /* broken skin round it: raised lip, then bruised and scraped */
    float lip=pre_lip, sore=exp(min(in_,0.0)/(.0045+.006*deep))*(cloth?.55:1.0), graze=smoothstep(.50,.72,vnoise(at*vec2(310.0,120.0)+seed))*sore;
    alb=mix(mix(skin,vec3(.150,.0085,.0070),clamp(sore*.9+graze*.6,0.0,1.0)),alb,hole); alb=mix(alb,vec3(.40,.060,.040),lip*.60*(cloth?0.0:1.0));
    cut=max(hole,clamp(sore*.62+graze*.35-.03,0.0,.92)); vec2 g=(det.xy*2.0-1.0)*hole*.8;
    N=normalize(woundN+(td_x*g.x+td_y*g.y)*.5);
    float ao=mix(1.0,det.w*mix(1.0,.42,smoothstep(.0,.012,sink)),hole), wet=mix(.35,.95,hole), rough=mix(mix(.42,det.z*.8,hole),.09,pool); t=max(t*(1.0-.85*hole),hole*pool*.30); coat=max(coat,2.0*hole);
    o0=vec4(N*.5+.5,1.0);
    if(u_pass>.5) o2=vec4(enc(alb*mix(1.0,ao,.6)),cut); else { vec3 lev=level(gl_FragCoord.xy/u_px,.10*u_scale.y/v_z); o2=vec4(enc(shade(alb,N,rough,ao,wet,vec3(.45,.13,.09),v_w,lev)),cut); }
    o1=vec4(0.0,wet*cut,rough,1.0);
  }
  if(u_burn>.004){ vec3 k=abs(n); vec2 s=k.x>k.y&&k.x>k.z?v_l.zy:k.y>k.z?v_l.xz:v_l.xy; vec2 at_=s*34.0+(vec2(fbm(s*21.0),fbm(s*21.0+9.0))-.5)*1.3+float(v_part)*7.3;
    float ch=smoothstep(0.0,.24,u_burn*1.5-fbm(v_l.xy*8.0+v_l.z*6.0+float(v_part)*3.7)*1.05-.06), edge_=ch*(1.0-ch)*4.0, wide=fbm(s*24.0+3.0), w1=mix(.035,.30,smoothstep(.46,.74,wide)); vec2 F=plates(at_*vec2(.62,.46)), F2=plates(at_*1.7+31.7); float gap=max(1.0-smoothstep(w1*.25,w1,F.y-F.x),(1.0-smoothstep(.02,.11,F2.y-F2.x))*.75*(1.0-smoothstep(.40,.60,wide))), grit=vnoise(s*420.0)*.5+vnoise(s*150.0)*.5;
    float live=smoothstep(.40,.72,vnoise(at_*.20+vec2(u_now*.35,-u_now*.55))*.7+vnoise(at_*.55-vec2(u_now*.2,u_now*.9))*.3), raw=gap*(1.0-live)*smoothstep(.08,.20,w1), ash=smoothstep(.60,.80,vnoise(s*96.0)*.6+vnoise(s*270.0)*.4)*(1.0-gap)*smoothstep(.40,.62,1.0-wide);
    float glow=ch*max(gap*(.06+.94*live),edge_*.55*smoothstep(.35,.7,grit))*(.75+.25*sin(u_now*9.0+at_.x));
    vec3 coal=vec3(.0095,.0082,.0076)+vec3(.040,.037,.035)*pow(grit,4.0)+vec3(.050,.0055,.0035)*edge_*.8; coal=mix(mix(coal,vec3(.150,.140,.130)*(.55+.9*grit),ash*.75),vec3(.200,.0085,.0060)*(.55+.75*grit),raw); N=normalize(mix(N,bump(v_w,normalize(v_n),-.0030*gap-.0012*F.x+.0007*grit),ch)); float rough=mix(mix(.86,.34,smoothstep(.48,.70,vnoise(s*38.0+11.0)*.75+grit*.25)),.95,ash); rough=mix(rough,.14,raw); t*=1.0-ch*.92;
    vec3 now=lin(o2.rgb); float had=cut/max(cut+ch*(1.0-cut),1e-4); vec3 hot=mix(vec3(1.0,.115,.010),vec3(1.0,.42,.070),smoothstep(.35,1.0,glow)); o0=vec4(N*.5+.5,1.0);
    if(u_pass<.5){ float on=min(1.0,u_burn*40.0); coal=mix(vec3(.085,.017,.008)*(.5+grit),coal,ch/max(max(ch,on),1e-3)); ch=max(ch,on); }      /* that picture has the flames painted over the skin already */
    if(u_pass>.5){ o2=vec4(enc(mix(mix(coal,now,had),hot,glow)),max(cut,ch)); o1=vec4(0.0,.05,rough,1.0-.45*glow); }
    else { vec3 lev=level(gl_FragCoord.xy/u_px,.14*u_scale.y/v_z); o2=vec4(enc(mix(shade(coal,N,rough,1.0-.6*gap,.05,vec3(.02),v_w,min(lev,vec3(2.0))),now,had)+hot*glow*glow*.95),max(cut,ch)); o1=vec4(0.0,.05,rough,1.0-.45*ch); }
    cut=max(cut,ch); }
  if(t<.0032&&cut<=0.0) return;      /* write clear and keep depth: a clean sleeve hides the bloody chest behind it */
  o3.x=-v_z;                         /* negative identifies skin, positive depth belongs to pieces */
  if(t>=.0032){
    float wet=max(smoothstep(.10,.75,fresh),min(1.0,coat*.12))*(cloth?.55:metal?.90:.78)*smoothstep(.0,.060,t);
    if(cut<.5) N=filmN;
    if(u_pass>.5&&u_burn<=.004&&!metal) N=normalize(N+viewDir*max(0.0,.34-dot(N,viewDir)));
    o0=vec4(N*.5+.5,fresh); o1=vec4(min(t,1.6)/1.6,max(wet,o1.g),cloth?.62:metal?.08:.12,u_burn>.004&&o1.a>.5?o1.a:1.0); }
  else if(u_pass<.5&&u_burn<=.004) o1=vec4(0);
})";

/* --- pieces ---------------------------------------------------------------- */
/* Only how near it is: see pieces_draw(). The shader before it is the same as when it is painted, so the depths are too. */
static const char k_near_fs[] = "#version 330 core\nvoid main(){}";
static const char k_prop_vs[] = R"(#version 330 core
invariant gl_Position; uniform float u_pass;      /* traced: solid() has no use for v_lev */
layout(location=0) in vec3 a_p; layout(location=1) in vec4 a_n; layout(location=2) in vec4 a_t; layout(location=3) in vec2 a_uv;
layout(location=4) in vec4 i_p; layout(location=5) in vec4 i_q; layout(location=6) in vec4 i_l; layout(location=7) in vec4 i_k; layout(location=8) in vec4 i_c; layout(location=9) in vec4 i_x;
uniform mat4 u_vp,u_last; out vec3 v_w,v_n,v_o; out vec4 v_t; out vec2 v_uv; out float v_z; out vec4 v_now,v_was; flat out vec4 v_c; flat out vec4 v_x; flat out vec3 v_lev; 
%LIGHT%
vec3 rot(vec4 q,vec3 v){ vec3 t=2.0*cross(q.xyz,v); return v+q.w*t+cross(q.xyz,t); }
void main(){ vec3 k=vec3(1.0+.5*i_l.w,1.0-i_l.w,1.0+.5*i_l.w), j=vec3(1.0+.5*i_x.y,1.0-i_x.y,1.0+.5*i_x.y), w=i_p.xyz+rot(i_q,a_p*i_p.w)*k, l=i_l.xyz+rot(i_k,a_p*i_p.w)*j;
  v_w=w; v_o=a_p*i_p.w; v_n=rot(i_q,a_n.xyz)/k; v_t=vec4(rot(i_q,a_t.xyz)*k,a_t.w); v_uv=a_uv; v_c=i_c; v_x=i_x; gl_Position=v_now=u_vp*vec4(w,1); v_was=u_last*vec4(l,1); v_z=gl_Position.w;
  vec4 c=u_vp*vec4(i_p.xyz,1); v_lev=u_pass<.5&&c.w>.05?max(level(c.xy/c.w*.5+.5,.30*u_scale.y/c.w),bodies()*.62):vec3(0); if(u_pass<.5&&i_x.w>-50.0) v_lev*=dusk(c); })";
static const char k_prop_fs[] = R"(#version 330 core
in vec3 v_w,v_n,v_o; in vec4 v_t; in vec2 v_uv; in float v_z; in vec4 v_now,v_was; flat in vec4 v_c; flat in vec4 v_x; flat in vec3 v_lev; uniform sampler2DArray u_col,u_det; uniform float u_layer;
%NOISE%
%LIGHT%
%FLESH%
void main(){ float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy-u_jit*u_px),0).r/512.0; if(sz<=.001||v_z>sz+.03+.004*v_z) discard;
  vec4 c=texture(u_col,vec3(v_uv,u_layer)), d=texture(u_det,vec3(v_uv,u_layer)); vec3 N=dot(v_n,v_n)>1e-12?normalize(v_n):vec3(0,1,0), t0=v_t.xyz-N*dot(N,v_t.xyz), T=dot(t0,t0)>1e-10?normalize(t0):normalize(abs(N.y)<.9?cross(N,vec3(0,1,0)):cross(N,vec3(1,0,0))), B=cross(N,T)*(v_t.w<0.0?-1.0:1.0); vec2 g=d.xy*2.0-1.0;
  N=normalize(T*g.x+B*g.y+N*sqrt(max(.02,1.0-dot(g,g)))); if(!gl_FrontFacing) N=-N; int kind=int(v_x.z+.5); bool hard=kind==2||kind==5;
  vec3 alb=lin(c.rgb)*mix(vec3(1),v_c.rgb,c.a); float wet=v_c.w, rough=clamp(d.z*mix(1.45,.80,wet),.05,1.0); alb*=mix(.62,1.0,smoothstep(.35,.8,wet));      /* what dries goes dark and dull */
  if(kind==0||kind==7||kind==9){ float f=vn3(v_o*vec3(30.0,240.0,240.0)+v_x.x), q=vn3(v_o*vec3(17.0,150.0,150.0)+60.0); alb*=.50+1.0*f; alb=mix(alb,vec3(.60,.43,.30),smoothstep(.66,.76,q)*.65); }      /* strands of muscle, white sinew between */
  float bare=kind==2?.78:kind==5?.70:kind==6?.80:kind==0?.36:kind==1?.72:kind==3?.74:kind==8?.62:kind==4?.58:.28, soak=sunk(v_w,v_x.w); bare-=soak*(hard?.75:.95);      /* it comes out covered in blood: most in every fold */
  slime(v_o*42.0+v_x.x*.37,v_w,1.0-d.w,bare,hard||kind==6?.25:1.0,wet,normalize(gl_FrontFacing?v_n:-v_n),alb,N,rough); alb*=1.0-.55*soak; alb=max(mix(vec3(lum(alb)),alb,kind==0||kind>6?1.22:1.04),vec3(0));      /* the pictures of these pieces are bloody already */
  sear(fract(v_x.z)/.45,v_o*42.0+v_x.x*.37,1.0-d.w,hard,alb,rough,wet,d.w);
  solid(alb,N,rough,d.w,wet,hard?vec3(.16,.10,.07):kind==6?vec3(.25,.18,.15):vec3(.52,.15,.10),v_w,v_z,v_lev,v_now,v_was); })";

/* --- loops of gut and strips of flesh --------------------------------------- */
static const char k_rope_vs[] = R"(#version 330 core
invariant gl_Position; uniform float u_pass;
uniform sampler2D u_nodes; uniform int u_first; uniform mat4 u_vp,u_last; out vec3 v_w,v_n,v_o; out float v_cap; out vec4 v_t; out vec2 v_uv; out float v_z; out vec4 v_now,v_was; flat out vec4 v_x; flat out float v_ground; flat out vec3 v_lev; 
%NOISE%
%LIGHT%
const int SIDES=14, STEPS=4;
vec4 node(int i,int k){ return texelFetch(u_nodes,ivec2(i*3+k,u_first+gl_InstanceID),0); }
void main(){ vec4 h=texelFetch(u_nodes,ivec2(144,u_first+gl_InstanceID),0)      /* kRopeNodes * 3 */; int last=int(h.y+.5); bool gut=h.x<8.5;
  /* Unused rows of shorter ropes collapse onto their closed tip. */
  ivec2 q=ivec2(gl_VertexID%(SIDES+1),min(gl_VertexID/(SIDES+1),last*STEPS));
  v_ground=node(1,2).w;
  float u=float(q.y)/float(STEPS); int i=min(int(u),last-1); float f=u-float(i);
  vec4 a=node(max(i-1,0),0),b=node(i,0),c=node(i+1,0),d=node(min(i+2,last),0); vec4 s1=node(i,1),s2=node(i+1,1);
  vec3 p=.5*(2.0*b.xyz+(c.xyz-a.xyz)*f+(2.0*a.xyz-5.0*b.xyz+4.0*c.xyz-d.xyz)*f*f+(3.0*b.xyz-a.xyz-3.0*c.xyz+d.xyz)*f*f*f);
  vec3 T=normalize(.5*((c.xyz-a.xyz)+2.0*(2.0*a.xyz-5.0*b.xyz+4.0*c.xyz-d.xyz)*f+3.0*(3.0*b.xyz-a.xyz-3.0*c.xyz+d.xyz)*f*f)+(c.xyz-b.xyz)*.02+vec3(0,1e-6,0));
  vec3 S=mix(s1.xyz,s2.xyz,f); S=normalize(S-T*dot(S,T)+1e-6); vec3 U=cross(T,S); float run=mix(s1.w,s2.w,f), r=mix(b.w,c.w,f), end=min(u,float(last)-u), seed=node(0,2).w;
  float ang=6.2831853*float(q.x)/float(SIDES), knot=gut?1.0+.10*sin(run*96.0+seed)+.22*(vnoise(vec2(run*26.0,seed))-.5):(.30+1.25*vnoise(vec2(run*70.0,seed)))*(.75+.6*vnoise(vec2(run*210.0,seed+3.0))); float cap=clamp(end/(gut?.45:.9),0.0,1.0); r*=knot*sqrt(max(0.0,1.0-(1.0-cap)*(1.0-cap)))*mix(.55+.9*vnoise(vec2(cos(ang)*1.7+seed,sin(ang)*1.7)),1.0,smoothstep(.0,.9,cap));      /* torn off, not cut */
  float flat_=gut?1.0:.45+.4*vnoise(vec2(run*40.0,seed+4.0)); vec3 o=S*cos(ang)+U*sin(ang)*flat_, w=p+o*r;
  v_o=vec3(cos(ang)*h.w,sin(ang)*h.w,run); v_cap=clamp(end/(gut?1.25:1.0),0.0,1.0); v_w=w; v_n=normalize(normalize(S*cos(ang)+U*sin(ang)/flat_)*max(cap,.05)+T*(u*2.0<float(last)?-1.0:1.0)*(1.0-cap)); v_t=vec4(T,1); float girth=6.2831853*h.w; v_uv=vec2(run/girth,ang/6.2831853); v_x=vec4(h.x,seed,h.z,cap);
  gl_Position=v_now=u_vp*vec4(w,1); v_was=u_last*vec4(mix(node(i,2).xyz,node(i+1,2).xyz,f)+(w-mix(b.xyz,c.xyz,f)),1); v_z=gl_Position.w;
  vec4 m=u_vp*vec4(node(last/2,0).xyz,1); v_lev=u_pass<.5&&m.w>.05?max(level(m.xy/m.w*.5+.5,.30*u_scale.y/m.w),bodies()*.62):vec3(0); if(u_pass<.5&&v_ground>-50.0) v_lev*=dusk(m); })";
static const char k_rope_fs[] = R"(#version 330 core
in vec3 v_w,v_n,v_o; in float v_cap; in vec4 v_t; in vec2 v_uv; in float v_z; in vec4 v_now,v_was; flat in vec4 v_x; flat in float v_ground; flat in vec3 v_lev; uniform sampler2DArray u_col,u_det; uniform vec4 u_tile[4]; uniform float u_pack;
%NOISE%
%LIGHT%
%FLESH%
void main(){ float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy-u_jit*u_px),0).r/512.0; if(sz<=.001||v_z>sz+.03+.004*v_z) discard;
  bool gut=v_x.x<8.5; vec4 t=u_tile[gut?0:3]; vec2 uv=vec2(v_uv.x*t.z/t.y+v_x.y*.13,v_uv.y);         /* one turn of the picture round it, same scale along it */
  vec4 c=u_pack>.5?texture(u_col,vec3(uv,t.x)):vec4(gut?vec3(.62,.36,.30):vec3(.5,.12,.09),0), d=u_pack>.5?texture(u_det,vec3(uv,t.x)):vec4(.5,.5,.3,1);
  vec3 N=dot(v_n,v_n)>1e-12?normalize(v_n):vec3(0,1,0), t0=v_t.xyz-N*dot(N,v_t.xyz), T=dot(t0,t0)>1e-10?normalize(t0):normalize(abs(N.y)<.9?cross(N,vec3(0,1,0)):cross(N,vec3(1,0,0))), B=cross(N,T); vec2 g=(d.xy*2.0-1.0)*(gut?1.0:.8); N=normalize(T*g.x+B*g.y+N*sqrt(max(.02,1.0-dot(g,g))));
  float wet=v_x.z, torn=1.0-smoothstep(.25,.95,v_cap+.35*(vn3(v_o*150.0)-.5)), rough=clamp(d.z*mix(1.4,.75,wet),.05,1.0); vec3 alb=lin(c.rgb); if(gut){ vec2 q=uv*vec2(3.0,5.0)+v_x.y; q+=(vec2(fbm(q),fbm(q+9.0))-.5)*1.4; float vein=smoothstep(.90,.985,1.0-abs(2.0*vnoise(q)-1.0))+.6*smoothstep(.92,.99,1.0-abs(2.0*vnoise(q*2.7+5.0)-1.0)); alb=mix(alb,vec3(.115,.012,.020),clamp(vein,0.0,1.0)*.7); }
  float soak=sunk(v_w,v_ground); slime(v_o*42.0+v_x.y,v_w,1.0-d.w,.22-.9*soak,gut?1.0:.5,wet,normalize(v_n),alb,N,rough); alb*=1.0-.5*soak; alb=mix(alb,vec3(.095,.0040,.0034)*(.4+1.2*vn3(v_o*260.0)),torn*.92); rough=mix(rough,.12+.45*vn3(v_o*190.0),torn); alb*=mix(.62,1.0,smoothstep(.35,.8,wet)); alb=max(mix(vec3(lum(alb)),alb,1.18),vec3(0));
  sear(fract(v_x.x)/.45,v_o*42.0+v_x.y,1.0-d.w,false,alb,rough,wet,d.w);
  solid(alb,N,rough,d.w,wet,gut?vec3(.60,.24,.17):vec3(.55,.15,.10),v_w,v_z,v_lev,v_now,v_was); })";

/* --- depth of the picture ------------------------------------------------
 * The game's own panels become -1 and nothing is ever drawn on them. A black
 * texel of the arena is a hole in the game's depth: it takes the wall's, and so
 * does a crack between two walls. Open air is 40 m deep. An in-between picture
 * has no depth of its own, only that of the poses it shows. */
static const char k_z_fs[] = "#version 330 core\nin float v_z; out vec4 o; void main(){ o=vec4(v_z*512.0); }";
/* The set by its own model: every surface that faces the camera | those without gaps */
static const char k_za_fs[] = "#version 330 core\nin vec3 v_w; in vec3 v_n; in float v_z; flat in float v_o; out vec4 o; uniform vec3 u_eye; void main(){ if(dot(v_n,u_eye-v_w)<=0.0) discard; float z=v_z*512.0; o=vec4(z,v_o>.5?1e9:z,0,0); }";
static const char k_zfix_fs[] = R"(#version 330 core
out vec4 o; uniform sampler2D u_own,u_depth,u_mask,u_scene; uniform int u_marks,u_half,u_lava,u_behind;
/* A panel: flat, and there is something to see. The cage hangs over a flat painting of its lava: that is no panel. */
bool panel(ivec2 q){ float k=texelFetch(u_depth,q,0).r; if(k>=-.5&&(u_marks==0||texelFetch(u_mask,q,0).r>.5)) return false; vec3 c=texelFetch(u_scene,q,0).rgb; float t=max(c.r,max(c.g,c.b));
  if(u_lava!=0&&float(q.y)<.62*float(textureSize(u_depth,0).y)&&abs(c.g-c.b)<.022&&(c.r<.055||(c.g>c.r*.17&&c.g<c.r*.31))) return false; return k<-.5||k>.5||t>.02; }
void main(){ ivec2 p=ivec2(gl_FragCoord.xy),m=textureSize(u_depth,0)-1; float n=texelFetch(u_depth,p,0).r,z=texelFetch(u_own,p,0).r;
  if(panel(p)){ int k=0; if(n>.5||n<-.5) k=9; else for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) k+=int(panel(clamp(p+ivec2(x,y),ivec2(0),m)));
    if(k>3&&n>=-.5){ vec3 c=texelFetch(u_scene,p,0).rgb; int more=0; bool lit=max(c.r,max(c.g,c.b))>.14; for(int i=0;i<16&&!lit;i++){ float a=float(i)*.3927; ivec2 q=clamp(p+ivec2(vec2(cos(a),sin(a))*(i%2==0?1.2:2.7)*float(m.y)/270.0),ivec2(0),m); if(panel(q)){ more++; c=texelFetch(u_scene,q,0).rgb; lit=max(c.r,max(c.g,c.b))>.14; } } if(!lit&&more<10) k=0; }   /* dark specks along the edge of a wall are no letters */
    if(k>3){ o=vec4(-1,0,0,0); return; } n=n>.5?n:0.0; }
  float s=texelFetch(u_own,p,0).g,fix=u_behind!=0?0.0:1.0;                                 /* something was drawn behind the openings: it stays */
  if(u_half!=0&&z<1e8){                                                                 /* an in-between picture: its poses are known exactly, what shows through bars only from the frame before */
    if(s>z+20.0&&n>.5&&abs(n-s)<abs(n-z)) z=s; vec3 c=texelFetch(u_scene,p,0).rgb; o=vec4(z,z==s&&max(c.r,max(c.g,c.b))<.010?fix:0.0,0,0); return; }
  if(n>.5){ o=vec4(n,0,0,0); return; }                                                     /* a black texel of a wall: the wall is there if the console draws it anywhere near */
  if(s<1e8){ int same=0; for(int i=0;i<28&&same<3;i++){ float a=float(i)*2.39996,r=(2.0+float(i*i)*.30)*float(m.y)/1080.0; ivec2 q=clamp(p+ivec2(vec2(cos(a),sin(a))*r),ivec2(0),m); float k=texelFetch(u_depth,q,0).r; if(k>.5&&abs(k-texelFetch(u_own,q,0).g)<14.0+.02*k) same++; } if(same>2){ o=vec4(s,fix,0,0); return; } }
  float wall=0.0,flat_=0.0,px=float(m.y)/1080.0,sum=0.0,at[12]; for(int i=0;i<12;i++) at[i]=0.0;       /* between the bars of a grate there is no wall */
  for(int i=0;i<12;i++){ float a=float(i)*2.39996,r=(2.0+float(i)*2.4)*px; ivec2 q=clamp(p+ivec2(vec2(cos(a),sin(a))*r),ivec2(0),m); float k=texelFetch(u_depth,q,0).r; if(k<-.5) flat_+=1.0; if(k<=.5) continue;
    if(u_marks!=0&&texelFetch(u_mask,q,0).r<.5) flat_+=1.0; else { at[i]=k; sum=max(sum,k); } }
  float far=0.0; for(int i=0;i<12;i++) if(at[i]>0.0&&at[i]>sum*.94){ wall+=1.0; far+=at[i]; }
  if(flat_>6.0){ o=vec4(-1,0,0,0); return; } if(z<1e8&&wall>3.5){ o=vec4(far/wall,fix,0,0); return; }
  int R=int(ceil(10.0*px)); for(int d=0;d<4;d++){ ivec2 e=d==0?ivec2(0,1):d==1?ivec2(1,0):d==2?ivec2(1,1):ivec2(1,-1); float a=0.0,b=0.0; int ia=0,ib=0;
    for(int i=1;i<=R&&(ia==0||ib==0);i++){ if(ia==0){ a=texelFetch(u_depth,clamp(p+e*i,ivec2(0),m),0).r; if(a>.5) ia=i; } if(ib==0){ b=texelFetch(u_depth,clamp(p-e*i,ivec2(0),m),0).r; if(b>.5) ib=i; } }
    if(ia>0&&ib>0&&ia+ib<=R+1&&abs(a-b)<150.0+.06*min(a,b)){ o=vec4(mix(a,b,float(ia)/float(ia+ib)),fix,0,0); return; } }
  o=vec4(20480.0,0,0,0); })";
/* The same repair for the screen-space look, which reads the console's own depth and marks. */
static const char k_fill_fs[] = R"(#version 330 core
layout(location=0) out vec4 o_z; layout(location=1) out vec4 o_mark; uniform sampler2D u_own,u_seen; uniform int u_half,u_behind;
void main(){ ivec2 p=ivec2(gl_FragCoord.xy); vec4 z=texelFetch(u_own,p,0); if(u_half!=0?z.r<.5||z.r>20000.0||(u_behind!=0&&texelFetch(u_seen,p,0).r==0.0):z.g<.5) discard; o_z=vec4(z.r); o_mark=vec4(1); })";
/* ... and a little of the wall's colour, or the light it adds leaves black specks: no light shows on black. */
static const char k_tint_fs[] = R"(#version 330 core
out vec4 o; uniform sampler2D u_own,u_scene;
void main(){ ivec2 p=ivec2(gl_FragCoord.xy),m=textureSize(u_own,0)-1; vec4 z=texelFetch(u_own,p,0); if(z.g<.5) discard; vec3 s=vec3(0); float w=1e-3,px=float(m.y)/1080.0,near=99.0;
  for(int i=0;i<24;i++){ float a=float(i)*2.39996,r=1.5+float(i)*.75; ivec2 q=clamp(p+ivec2(vec2(cos(a),sin(a))*r*px),ivec2(0),m); vec2 k=texelFetch(u_own,q,0).rg; if(k.g>.5||k.r<.5||abs(k.r-z.r)>20.0+.04*z.r) continue; float k_=1.0/(1.0+r*r*r*.2); s+=texelFetch(u_scene,q,0).rgb*k_; w+=k_; near=min(near,r); }
  o=vec4(s/w*.72*exp(-max(near-1.5,0.0)*.16),1); })";
static const char k_over_fs[] = "#version 330 core\nin vec2 v_uv; out vec4 o; uniform sampler2D u_s; void main(){ vec4 c=texture(u_s,v_uv); if(c.a<.5) discard; o=vec4(c.rgb,1); }";

/* Solid pieces in front of what the game drew. */
static const char k_zall_fs[] = R"(#version 330 core
out vec4 o; uniform sampler2D u_solid,u_depth; void main(){ ivec2 p=ivec2(gl_FragCoord.xy); float z=texelFetch(u_depth,p,0).r, s=texelFetch(u_solid,p,0).r; o=vec4(s>0.0&&z>.5?min(z,s*512.0):z); })";
/* Two texels. How much of the picture the game is showing: it fades the arena to
 * black behind its result screen, and blood has to go with it. And what a white
 * thing would look like where the fighters stand, read off their own limbs. */
static const char k_show_fs[] = R"(#version 330 core
out vec4 o; uniform sampler2D u_scene,u_depth; uniform vec4 u_at[40],u_ground[40]; uniform int u_n,u_m; uniform float u_left;
void main(){
  if(gl_FragCoord.x<1.0){ float s=0.0;
    for(int y=0;y<10;y++) for(int x=0;x<16;x++){ vec3 c=textureLod(u_scene,(vec2(x,y)+.5)/vec2(16,10),0.0).rgb; s+=min(max(c.r,max(c.g,c.b))/.08,1.0); }
    o=vec4(min(smoothstep(.06,.22,s/160.0),pow(u_left,2.2))); return; }
  if(gl_FragCoord.x>2.0){ float s=0.0,w=0.0;      /* the brighter spots count more: there are cracks and shadows in every floor */
    for(int i=0;i<u_m;i++){ vec4 a=u_ground[i]; if(any(lessThan(a.xy,vec2(.01)))||any(greaterThan(a.xy,vec2(.99)))) continue; float z=textureLod(u_depth,a.xy,0.0).r/512.0; if(z<=.001||abs(z-a.z)>.30) continue;
      float l=min(dot(pow(textureLod(u_scene,a.xy,0.0).rgb,vec3(2.2)),vec3(.2126,.7152,.0722)),.05)+1e-5; s+=l*l; w+=l; }
    o=vec4(w>0.0?s/w:.0160); return; }
  vec3 c=vec3(0); float w=1e-3;
  for(int i=0;i<u_n;i++){ vec4 a=u_at[i]; if(any(lessThan(a.xy,vec2(.01)))||any(greaterThan(a.xy,vec2(.99)))) continue; float z=textureLod(u_depth,a.xy,0.0).r/512.0; if(z<=.001||abs(z-a.z)>.45) continue;
    vec3 q=pow(textureLod(u_scene,a.xy,0.0).rgb,vec3(2.2)); if(q.r>4.0*max(q.g,q.b)) continue; c+=min(q,vec3(.8)); w+=1.0; }
  c/=w; float l=dot(c,vec3(.2126,.7152,.0722)); o=vec4(min(mix(vec3(l),c,.35)/.34,vec3(1.1)),1); })";

/* --- liquid in the air ------------------------------------------------------
 * One screen-space fluid from three sources: the simulated drops, the droplets
 * of the compute pass, and sheets that burst out of an opening, tear into
 * strings and end as beads. Two targets, added up: millimetres, cover, depth and
 * weight | normal. The weight falls off steeply behind the nearest liquid. */
static const char k_spot[] = R"(
uniform mat4 u_vp; uniform vec2 u_scale; uniform vec2 u_px; uniform vec3 u_set_lo,u_set_hi;      /* the arena: past it all is black */ out vec2 v_q; flat out vec4 v_g; flat out vec2 v_d; out float v_z;
void none(){ gl_Position=vec4(2,2,2,1); v_q=vec2(0); v_g=vec4(0); v_d=vec2(1,0); v_z=1.0; }
/* A bead of radius r, drawn out to at +- ax. Negative weight marks a continuous stream with its full cross-section. */
void spot(vec3 at,vec3 ax,float r,float k){ bool stream=k<0.0; k=abs(k);
  if(!stream&&r>.0035) r=.0035+.0025*(1.0-exp((.0035-r)/.0030));      /* what flies as one lump of several millilitres is drawn as a drop, not as a cherry */ if(any(lessThan(at,u_set_lo))||any(greaterThan(at,u_set_hi))){ none(); return; } vec4 c0=u_vp*vec4(at-ax,1), c1=u_vp*vec4(at+ax,1); float w=max(.05,.5*(c0.w+c1.w)); if(min(c0.w,c1.w)<.06||k<=0.0){ none(); return; }
  vec2 s0=c0.xy/c0.w*u_px*.5, s1=c1.xy/c1.w*u_px*.5;       /* window px, origin at the centre */
  vec2 d=s1-s0; float hl=.5*length(d); vec2 dir=hl>.01?d/(2.0*hl):vec2(1,0);
  float rp=r*u_scale.y/w*u_px.y*.5; rp=min(rp,u_px.y*(stream?.035:mix(.017,.0060,smoothstep(.4,1.8,hl/max(rp,.01)))));      /* right at the lens a cord stays a cord: as wide as it is there it was a flat red kite */
  if(rp<.62){ k*=rp*rp/(.62*.62); rp=.62; }
  vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1)*2.0-1.0; vec2 e=q*vec2(hl+rp+1.0,rp+1.0);
  v_q=e; v_g=vec4(hl,rp,r,k); v_d=dir; v_z=w; vec2 s=.5*(s0+s1)+dir*e.x+vec2(-dir.y,dir.x)*e.y; gl_Position=vec4(s/(u_px*.5)*w,0,w); }
)";
/* Reconstructed liquid has a real front surface. Its depth and normal use
 * the same units as airborne spray, so both share lighting and reflections. */
static const char k_liquid_vs[] = R"(#version 330 core
layout(location=0) in vec3 a_p; layout(location=1) in vec3 a_n;
uniform mat4 u_vp; uniform mat3 u_view;
out vec3 v_n; out float v_z;
void main(){
  gl_Position=u_vp*vec4(a_p,1);
  v_n=u_view*a_n; v_z=gl_Position.w;
})";
static const char k_liquid_fs[] = R"(#version 330 core
in vec3 v_n; in float v_z; uniform sampler2D u_depth; uniform float u_near;
layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
void main(){
  float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy),0).r/512.0;
  if(sz<=v_z) discard;
  float wet=smoothstep(0.0,.024,sz-v_z);
  vec3 n=normalize(v_n);
  float weight=wet*exp(clamp((u_near-v_z)*30.0-2.0,-9.0,5.0));
  o0=vec4(wet*(4.0+8.0*abs(n.z)),wet,(v_z-u_near)*weight,weight);
  o1=vec4(n.xy*weight,0,0);
})";
static const char k_fluid_vs[] = R"(#version 330 core
layout(location=0) in vec4 a_p; layout(location=1) in vec4 a_v; uniform float u_axis; uniform float u_fine; uniform float u_back;
%SPOT%
float h11(float x){ x=fract(x*.1031); x*=x+33.33; x*=x+x; return fract(x); }
void main(){ if(u_fine>.5&&a_v.w<=0.0){ none(); return; } vec3 at=a_p.xyz-a_v.xyz*u_back; if(u_fine<.5){ spot(at,a_v.xyz*u_axis,a_p.w,a_v.w); return; }
  float h=h11(float(gl_InstanceID)+.37), k=min(1.0,a_v.w*4.0), r=a_p.w, v=length(a_v.xyz)+1e-4; bool core=u_axis<=0.0;      /* the dense core hangs together in cords, the spray is a few heavy drops among many that are dust */
  if(core) r*=.50+1.0*h*h; else { if(h<.62){ none(); return; } h=(h-.62)/.38; r*=.55+1.0*h*h+4.2*pow(h,14.0); }
  float s=min(v*(core?1.0/190.0:1.0/300.0),r*(core?4.0:1.6+3.2*h)); spot(at,a_v.xyz/v*s,r,k); })";
static const char k_fluid_fs[] = R"(#version 330 core
in vec2 v_q; flat in vec4 v_g; flat in vec2 v_d; in float v_z; layout(location=0) out vec4 o0; layout(location=1) out vec4 o1; uniform sampler2D u_depth; uniform float u_near;
void main(){
  float long_=v_g.x+v_g.y, m=clamp(v_g.x/v_g.y*.7-.1,0.0,1.0), x=v_q.x/long_; if(abs(x)>=1.0||v_g.w<=0.0) discard;
  float w=v_g.y*sqrt(1.0-x*x)*mix(1.0,mix(.22,1.0,smoothstep(-1.0,.65,x)),m); { float s=fract(v_g.z*9137.0+v_d.x*3.7); w*=mix(1.0,.30+.80*(.5+.5*sin(x*(4.5+5.0*s)+s*40.0)),m*smoothstep(1.6,3.2,v_g.y)); }      /* a long one is about to part: a thread with beads, not a leaf */ vec2 b=vec2(mix(v_q.x/v_g.y,x*x*x,m),v_q.y/max(w,.3)); float d=mix(length(v_q/v_g.y),abs(b.y),m), in_=mix((1.0-d)*v_g.y,w-abs(v_q.y),m); if(in_<=-.5) discard;
  float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy),0).r/512.0; if(sz<=.001||v_z-v_g.z>sz) discard;   /* HUD and occluders win */
  float cov=clamp(in_+.5,0.0,1.0)*min(1.0,2.0*max(w,.12))*v_g.w, t=2000.0*v_g.z*(w/v_g.y)*sqrt(max(.04,1.0-min(d*d,.96))), W=cov*exp(clamp((u_near-v_z)*30.0-2.0,-9.0,5.0)); b*=min(1.0,.97/max(length(b),1e-3));
  o0=vec4(t*cov,cov,(v_z-u_near)*W,W); o1=vec4((v_d*b.x+vec2(-v_d.y,v_d.x)*b.y)*W,0,0);
})";
/* How a burst flies, in closed form: any moment, any picture rate, no state. */
static const char k_fly[] = R"(
uniform vec4 u_so,u_sd,u_sn,u_sq; uniform int u_shape;      /* origin, seconds old | axis, spread | normal, lift | speed, seconds it runs, size, seed */
uniform float u_kill;      /* 1 for a kill: the camera stands in the middle of it, and what jets is a cord, not a pipe */
const float TAU=6.2831853;
float around(float a,float k,float s){ float f=TAU*a; return vnoise(vec2(cos(f),sin(f))*k+vec2(s,s*1.7)); }
void basis(vec3 d,out vec3 t,out vec3 s){ t=normalize(abs(d.y)<.9?cross(d,vec3(0,1,0)):cross(d,vec3(1,0,0))); s=cross(d,t); }
/* Velocity a spot of the sheet leaves with, and how late. x: round it or across it, y: 0 the front edge, 1 the source. */
vec3 launch(vec2 ab,float in_,out float late){
  vec3 d=u_sd.xyz,n=u_sn.xyz,t,s; basis(d,t,s); float q=u_sq.w+in_*17.3, f=TAU*ab.x, b=ab.y, run=.10+1.15*pow(max(1.0-b,0.0),.75);
  float lobe=around(ab.x,1.15,q), tip=around(ab.x,4.6,q+9.0+b*2.4), v=run*mix(.28,1.70,smoothstep(.25,.75,lobe))*(.40+1.15*tip); vec3 r=t*cos(f)+s*sin(f), o; late=0.0;
  if(u_shape==1){ float x=ab.x*2.0-1.0; vec3 w=normalize(vec3(-d.z,0,d.x)+1e-5); o=d+w*x*1.25+vec3(0,(vnoise(vec2(x*2.2+q,b*1.4))-.5)*.55+.16*in_,0); v=run*(1.0-.72*x*x)*(.50+1.0*vnoise(vec2(x*5.0+q,3.0))); }
  else if(u_shape==2) o=vec3(d.x*.30,1.0,d.z*.30)+r*(.10+.42*lobe)*(1.0-.4*b);
  else if(u_shape==3){ float y=ab.x*2.0-1.0; vec3 w=normalize(vec3(0,1,0)-d*d.y+1e-5); o=d+w*y*.85+cross(d,w)*((vnoise(vec2(y*1.7+q,b*1.3))-.5)*.5+.14*in_); v=run*(1.0-.60*y*y)*(.50+1.0*vnoise(vec2(y*4.6+q,5.0))); late=.045*ab.x; }
  else if(u_shape==4){ vec3 a,c; basis(n,a,c); o=n*(.25+.75*lobe)+a*cos(f)+c*sin(f)+vec3(0,.18,0); }
  else if(u_shape==5) o=vec3(cos(f),.14+.55*lobe*(1.0-.5*b),sin(f));
  else if(u_shape==6){ late=b*u_sq.y; o=d+(vec3(vnoise(vec2(late*11.0,q)),vnoise(vec2(late*11.0,q+5.0)),vnoise(vec2(late*11.0,q+11.0)))-.5)*.30+r*(.012+.05*tip)*(u_kill>.5?.24:1.0); if(u_kill>.5) o+=(vec3(vnoise(vec2(late*31.0,q+2.0)),vnoise(vec2(late*31.0,q+7.0)),vnoise(vec2(late*31.0,q+13.0)))-.5)*.13; v=(1.0-.45*b)*(.86+.28*vnoise(vec2(late*23.0,q+3.0))); }
  else o=d+r*tan(min(u_sd.w,1.2))*(.20+1.1*lobe)*(.45+1.1*tip)*(1.0-.35*b)*(1.0-.55*in_);
  return normalize(o)*v*u_sq.x*(u_shape==6?1.0:1.14)*(1.0+.30*in_); }
vec3 fly(vec3 v,float t,float k){ float e=exp(-k*t); return u_so.xyz+v*((1.0-e)/k)-vec3(0,9.81,0)*((k*t-1.0+e)/(k*k)); }
vec3 sheet(vec2 ab,float in_,out float t){ float late; vec3 v=launch(ab,in_,late); t=max(0.0,u_so.w-late); bool cord=u_kill>.5&&u_shape==6; float q=u_sq.w+in_*5.0, y=q+ab.y*(cord?6.0:2.3), x=cord?.25:ab.x;      /* a cord sways as one: it does not spread into a band */
  return fly(v,t,1.5)+(vec3(around(x,3.1,y),around(x,3.1,y+21.0),around(x,3.1,y+43.0))-.5)*.085*min(1.0,t*8.0)*sqrt(u_sq.z); }
)";
static const char k_sheet_vs[] = R"(#version 330 core
uniform mat4 u_vp; uniform ivec2 u_grid; out vec2 v_c; out vec3 v_n; out vec3 v_p; out float v_z; out float v_t; flat out float v_in;
%NOISE%
%FLY%
void main(){ int stride=u_grid.x+1; vec2 ab=vec2(gl_VertexID%stride,gl_VertexID/stride)/vec2(u_grid); float t,s; v_in=float(gl_InstanceID);
  vec3 p=sheet(ab,v_in,t); float dy=ab.y>.5?-.006:.006;
  vec3 dxp=sheet(ab+vec2(.006,0),v_in,s)-p, dyp=sheet(ab+vec2(0,dy),v_in,s)-p;
  v_n=cross(dxp,dyp)*sign(dy); v_c=ab; v_t=t; v_p=p; gl_Position=u_vp*vec4(p,1); v_z=gl_Position.w; })";
static const char k_sheet_fs[] = R"(#version 330 core
in vec2 v_c; in vec3 v_n; in vec3 v_p; in float v_z; in float v_t; flat in float v_in; uniform vec3 u_set_lo,u_set_hi; layout(location=0) out vec4 o0; layout(location=1) out vec4 o1;
uniform sampler2D u_depth; uniform vec2 u_px,u_scale; uniform mat3 u_view; uniform float u_near; uniform vec3 u_cells;      /* cells round, along, and 1 when it closes on itself */
%NOISE%
%FLY%
vec2 h22(vec2 p){ float n=h21(p); return vec2(n,h21(p+n*17.0+3.1)); }
/* Distance to the nearest seam between two cells, to the seam after it, a number for the cell; over: the way across the seam. */
vec3 web(vec2 c,float s,out vec2 over){ vec2 n=floor(c),f=c-n,mr=vec2(0),mg=vec2(0); float md=8.0;
  for(int j=-1;j<=1;j++) for(int i=-1;i<=1;i++){ vec2 g=vec2(i,j),k=n+g; if(u_cells.z>.5) k.x=mod(k.x,u_cells.x); vec2 r=g+.12+.76*h22(k+s)-f; float d=dot(r,r); if(d<md){ md=d; mr=r; mg=g; } }
  float e=8.0,e2=8.0; over=vec2(1,0); for(int j=-2;j<=2;j++) for(int i=-2;i<=2;i++){ vec2 g=mg+vec2(i,j),k=n+g; if(u_cells.z>.5) k.x=mod(k.x,u_cells.x); vec2 r=g+.12+.76*h22(k+s)-f,o=r-mr; if(dot(o,o)>1e-5){ o=normalize(o); float w=dot(.5*(mr+r),o); if(w<e){ e2=e; e=w; over=o; } else e2=min(e2,w); } }
  vec2 id=n+mg; if(u_cells.z>.5) id.x=mod(id.x,u_cells.x); return vec3(e,e2,h21(id+s+7.7)); }
void main(){ if(v_t<=.0005||v_t>=(u_kill>.5?(u_shape==6?.62:.48):.70)||any(lessThan(v_p,u_set_lo))||any(greaterThan(v_p,u_set_hi))) discard; float sz=texelFetch(u_depth,ivec2(gl_FragCoord.xy),0).r/512.0; if(sz<=.001||v_z>sz) discard;
  float q=floor(u_sq.w)+v_in*31.0,t=v_t,b=v_c.y; vec2 c=v_c*u_cells.xy; c+=(vec2(around(v_c.x,3.3,q+c.y*.9),around(v_c.x,3.3,q+30.0+c.y*.9))-.5)*.75; c+=(vec2(vnoise(c*1.9+q),vnoise(c*1.9+q+60.0))-.5)*.55;
  float reach=vnoise(vec2(c.x*1.5,q))*.70+vnoise(vec2(c.x*4.1,q+4.0))*.30, front=b-.010-.62*pow(1.0-reach,1.6)*(1.0-.45*smoothstep(.05,.20,t)); if(front<=0.0) discard;
  vec2 o,o9; vec3 k=web(c,q,o); float m=2.0*v_z/(u_scale.y*u_px.y), fw=length(vec2(dot(dFdx(c),o),dot(dFdy(c),o)))+1e-5;      /* cells in a pixel, taken from c, which is smooth: fwidth of the distance is nought where a string's crest runs through, and makes dots of it */
  float open=smoothstep(-.030,.075,t-.105*k.z*k.z-.035*b), tiny=smoothstep(.10,.34,fw), w=mix(mix(.80,.110,open)*(1.0-.50*smoothstep(.18,.65,t)),1.1,tiny*(1.0-smoothstep(.10,.30,t)));                      /* cells of a few pixels are closed; holes, there from the first picture, wider at the front */
  { vec3 k2=web(c*1.7+7.0,q+5.0,o9); w=min(w,mix(w,max(.10,k2.x*1.6+.12*k2.z),step(.42,k2.z)*(1.0-smoothstep(.0,.30,b-.35*k.z)*.6)*(1.0-smoothstep(.04,.14,fw)))); }      /* small tears in the skin between */
  w*=1.0+smoothstep(.06,.30,t)*3.0*(1.7*vnoise(c*2.4+q)-1.08);                                                                          /* strings neck and part */
  w*=smoothstep(0.0,.10+.20*reach,front);      /* fingers of all lengths */
  w*=mix(1.0,(1.0-smoothstep(.80,1.0,b)),smoothstep(.04,.14,t)); if(u_cells.z<.5) w*=smoothstep(.0,.06,min(v_c.x,1.0-v_c.x)-.26*vnoise(vec2(c.y*2.6,q))*vnoise(vec2(c.y*7.0,q+3.0)));
  float thick=(.0014+.0070*k.z*k.z*k.z+.0025*vnoise(c*3.1+q))*sqrt(u_sq.z); if(u_kill>.5) thick=min(thick,min(.0065,.0042*v_z)); else thick*=.80/(1.0+1.3*t);      /* past the lens a string stays a string */
  w=mix(w,min(w,thick*fw/m),open);        /* a string is millimetres thick, however wide the sheet has flown */
  if(u_kill<.5){
    /* A fast sheet can stretch a single cell across the screen. Break its outer
     * strands into beads sooner, keeping the splash near the impact intact. */
    float stretch=smoothstep(.45,1.35,length(v_p-u_so.xyz));
    float age=t*(1.0+.65*stretch);
    float u=dot(c,vec2(-o.y,o.x)), n=.56*vnoise(vec2(u*23.0,k.z*91.0+q))+.44*(.5+.5*cos(u*41.0+17.0*vnoise(c*3.1+q+20.0)));
    float part=mix(mix(-.45,.34,smoothstep(.12,.50,age)),1.05,smoothstep(.50,.70,age));
    w*=mix(1.0,1.9*smoothstep(part,part+.30,n),smoothstep(.09,.30,age));
  }
  if(w<=.0004) discard; float r=min(1.0/3.0,3.0*w), h=max(0.0,1.0-(k.y-k.x)/r), e=k.x-h*h*r*.25;      /* where strings meet the corner is as round as they are thick, not as the cell is wide: that was a red board half a metre long */
  float gone=u_kill<.5?0.0:u_shape==6?smoothstep(.28,.62,t):smoothstep(.20,.48,t), cov=clamp((w-e)/fw+.5,0.0,1.0)*min(1.0,2.0*w/fw)*(1.0-gone); if(cov<=.004) discard;      /* that much of it, that fast, is drops at once */
  if(u_kill>.5){ vec3 y=u_view*v_n; float a=abs(dot(y,normalize(vec3((gl_FragCoord.xy/u_px*2.0-1.0)/u_scale,1.0))))/max(length(y),1e-9); cov*=smoothstep(.8,2.2,v_z)*mix(1.0,smoothstep(.06,.34,a),open); if(cov<=.004) discard; }      /* seen from its edge all strings of a sheet fall into one: a red board. Right at the lens too */
  float R=min(w*m/fw,.0085*u_sq.z), x=clamp(e/w,0.0,1.0), skin=vnoise(vec2(c.x*5.5,c.y*1.9)+q), mm=mix((.10+1.3*k.z*skin*skin+3.4*(1.0-smoothstep(0.0,.12,front))+3.6*smoothstep(.45,.95,x))*u_sq.z/(1.0+5.0*t),2000.0*R*sqrt(max(.05,1.0-x*x)),open);
  vec3 s=u_view*v_n; float l=length(s); s=l>1e-12?s/l:vec3(0,0,-1); if(s.z>0.0) s=-s; s.xy+=(vec2(vnoise(c*vec2(9.0,3.0)+q),vnoise(c*vec2(9.0,3.0)+q+40.0))-.5)*1.35; vec2 g=vec2(dot(dFdx(c),o),dot(dFdy(c),o)); g/=max(length(g),1e-6); vec2 y=mix(s.xy,g*x*.8+s.xy*.30,open*(1.0-smoothstep(.10,.30,fw))*smoothstep(1.2,3.0,w/fw)); y*=min(1.0,.97/max(length(y),1e-3));
  float W=cov*exp(clamp((u_near-v_z)*30.0-2.0,-9.0,5.0)); o0=vec4(mm*cov,cov,(v_z-u_near)*W,W); o1=vec4(y*W,0,0); })";
/* What the sheet turns into. */
static const char k_bead_vs[] = R"(#version 330 core
%NOISE%
%FLY%
%SPOT%
/* Two in three hang on a cord that has just parted: drops one behind the other on one path. The rest flies alone. */
void main(){ float i=float(gl_InstanceID),q=u_sq.w,n=floor(i/11.0),j=(i-n*11.0)/11.0; bool cord=mod(n,3.0)<1.5; float m=cord?n+.31:i;
  vec2 a=vec2(h21(vec2(m*.7311,q)),h21(vec2(q+3.0,m*.5117))),c=vec2(h21(vec2(i*.3711+9.0,q)),h21(vec2(q+7.0,i*.9133))),h=vec2(h21(vec2(i*.6173+4.0,q)),h21(vec2(q+1.0,i*.2371)));
  float in_=mod(cord?n:i,2.0),late; vec3 v=launch(vec2(a.x,pow(a.y,1.5)),in_,late), w=vec3(h21(a+1.3),h21(a+5.1),h21(a+8.9))-.5; v*=cord?.78+.40*j+.05*c.x+.25*a.y:.80+.55*c.x; v+=w*u_sq.x*(u_shape==6?.07:.17); if(cord) v+=(vec3(c,h.x)-.5)*u_sq.x*.020;
  float big=pow(c.y,cord?4.0:9.0), r=(.0011+(cord?.0085:.0125)*big+.0016*h.x)*pow(u_sq.z,.34), k=1.1+.0014/r, t=u_so.w-late, from=.012+.10*h.y+.04*a.y, life=.45+.75*h.x; if(!cord&&c.x<.35||t<=from||t>=life){ none(); return; }
  float e=exp(-k*t); vec3 now=v*e-vec3(0,9.81,0)*((1.0-e)/k); float s=length(now)+1e-4; spot(fly(v,t,k),now/s*min(s/360.0,r*(.9+5.0*exp(-t*9.0))),r,smoothstep(0.0,.03,t-from)*(1.0-smoothstep(life*.75,life,t))); })";

/* --- mist: eight view-depth slices in one tiled target -------------------- */
static const char k_mist_vs[] = R"(#version 330 core
layout(location=0) in vec4 a_p; layout(location=1) in vec2 a_d;
uniform mat4 u_vp; uniform vec2 u_scale; uniform vec2 u_range; out vec2 v_q; flat out vec4 v_g; out vec2 v_cl; flat out int v_s;
void main(){ int s=gl_VertexID/6; int v=gl_VertexID%6; vec2 q=vec2((v==1||v==4||v==5)?1.0:-1.0,(v==2||v==3||v==5)?1.0:-1.0);
  vec4 c=u_vp*vec4(a_p.xyz,1); float R=a_p.w*(a_d.y>=0.0?1.3:1.0), z=mix(u_range.x,u_range.y,(float(s)+.5)/8.0), dz=(z-c.w)/R;      /* blood hangs wide of the blow */
  float amp=a_d.x*exp(-2.2*dz*dz);
  if(c.w<.15||amp<.002){ gl_Position=vec4(2,2,2,1); v_q=vec2(0); v_g=vec4(0); v_cl=vec2(0); v_s=0; return; }
  vec2 n=c.xy/c.w+q*R*1.6*u_scale/c.w; v_q=q*1.6; v_g=vec4(amp,a_d.y,R,0); v_cl=n; v_s=s;
  vec2 tile=vec2(s%4,s/4); gl_Position=vec4((tile+n*.5+.5)/vec2(4,2)*2.0-1.0,0,1); })";
static const char k_mist_fs[] = R"(#version 330 core
in vec2 v_q; flat in vec4 v_g; in vec2 v_cl; flat in int v_s; out vec4 o; uniform float u_time;
%NOISE%
void main(){ if(any(greaterThan(abs(v_cl),vec2(1)))) discard; float r=length(v_q); if(r>1.6) discard;
  vec2 k=v_q*1.9+v_g.y*.013+vec2(u_time*.15,float(v_s)*1.7); k+=(vec2(fbm(k*1.7+3.1),fbm(k*1.7+9.7))-.5)*1.5; float n=fbm(k)*.65+fbm(k*3.3+5.0)*.35; bool blood=v_g.y>=0.0; float d=v_g.x*(blood?mix(exp(-2.4*r*r),exp(-7.0*r*r)*1.5,.55)*smoothstep(.38,.66,n)*5.0:exp(-2.4*r*r)*smoothstep(.30,.72,n)*2.1);      /* torn into wisps; blood hangs thickest where the blow landed */ o=vec4(d,v_g.y<-9e4?-d:v_g.y<0.0?d:0.0,0,0); })";

/* --- composite ----------------------------------------------------------- */
static const char k_full_vs[] = R"(#version 330 core
out vec2 v_uv; void main(){ vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); v_uv=p; gl_Position=vec4(p*2.0-1.0,0,1); })";
static const char k_see[] = R"(
float sceneZ(vec2 uv){ return texture(u_depth,uv).r/512.0; }
vec3 vpos(vec2 uv,float z){ vec2 n=uv*2.0-1.0; return vec3(n.x*z/u_scale.x,n.y*z/u_scale.y,z); }   /* +y up, +z away */
vec2 uvof(vec3 p){ return vec2(p.x*u_scale.x,p.y*u_scale.y)/p.z*.5+.5; }
)";
/* Pieces and openings into the picture, and the shade they throw on what they
 * lie on or hang in front of. */
static const char k_base_fs[] = R"(#version 330 core
in vec2 v_uv; out vec4 o; uniform sampler2D u_flesh,u_solid,u_m; uniform float u_reach,u_now; uniform mat3 u_view;
%NOISE%
%LIGHT%
%SEE%
void main(){ vec3 c=texture(u_scene,v_uv).rgb; vec4 f=texelFetch(u_flesh,ivec2(gl_FragCoord.xy),0); float s=texelFetch(u_solid,ivec2(gl_FragCoord.xy),0).r, z=sceneZ(v_uv);
  vec3 P0=vpos(v_uv,max(z,.001)), pc0=cross(dFdx(P0),dFdy(P0)), n0=dot(pc0,pc0)>1e-12?normalize(pc0):vec3(0,0,-1);
  if(s<=0.0&&z>.001&&u_reach>0.0){ vec3 P=P0, n=n0; if(dot(n,P)>0.0) n=-n; float r=u_reach*u_scale.y/z*.5, dim=0.0, t=6.2831853*fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))));
    for(int i=0;i<14;i++){ float a=t+float(i)*2.39996, k=r*sqrt((float(i)+.4)/14.0); vec2 q=v_uv+vec2(cos(a)*u_px.y/u_px.x,sin(a))*k; float y=texture(u_solid,q).r; if(y<=0.0) continue; vec3 d=vpos(q,y)-P; float l=length(d); dim+=clamp(dot(n,d)/max(l,1e-4)*.8+.25,0.0,1.0)*(1.0-smoothstep(u_reach*.25,u_reach*1.1,l)); }
    c=enc(lin(c)*(1.0-min(dim/14.0*2.4,.80))); }
  vec3 s_=lin(c), t_=lin(f.rgb); float k=texelFetch(u_m,ivec2(gl_FragCoord.xy),0).a; if(k>.5&&k<.999){ vec3 P=vpos(v_uv,z), W=u_eye+P*u_view; float t=tongues(vec2(dot(W,vec3(u_view[0].x,0.0,u_view[2].x)),W.y),u_now), heat=min(1.0,dot(s_,vec3(.40,.36,.24))*1.5); t_+=mix(mix(vec3(.45,.035,.002),vec3(1.0,.17,.012),smoothstep(.05,.40,t)),mix(vec3(1.0,.42,.06),vec3(1.0,.70,.26),smoothstep(.80,1.0,t)),smoothstep(.40,.80,t))*(t*heat*1.5)*(1.0-k)/.45; }      /* the flames in front of charred skin */
  o=vec4(mix(c,enc(mix(s_,t_,f.a)),step(.001,f.a)),1); })";
static const char k_comp_fs[] = R"(#version 330 core
in vec2 v_uv; layout(location=0) out vec4 o; layout(location=1) out vec4 o_mat;
uniform sampler2D u_n,u_m,u_fluid,u_fluidn,u_mist,u_flesh,u_solid; uniform vec2 u_range; uniform mat3 u_view; uniform float u_lit,u_near; uniform int u_debug; uniform vec4 u_lens;
%NOISE%
%LIGHT%
%SEE%
%EMBERS%
vec3 haze(float k){ return k<0.0?mix(vec3(.36,.018,.013),vec3(.070,.062,.056),-k):mix(vec3(.36,.018,.013),vec3(.62,.60,.58),k); }      /* blood, smoke, steam */
vec3 reflect_scene(vec3 p,vec3 r,float rough,out float hit){
  hit=0.0; float st=.045*(1.0+p.z*.2), t=st*(.6+fract(sin(dot(gl_FragCoord.xy,vec2(12.98,78.2)))*43758.5)); vec3 last=vec3(0);
  for(int i=0;i<30;i++){ vec3 q=p+r*t; if(q.z<.1) break; vec2 uv=uvof(q); if(any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1)))) break;
    float z=sceneZ(uv); if(z>.001&&q.z>z+.01&&q.z-z<.22+st){ float a=t-st,b=t; for(int k=0;k<4;k++){ float m=.5*(a+b); vec3 w=p+r*m; float zz=sceneZ(uvof(w)); if(zz>.001&&w.z>zz) b=m; else a=m; }
      uv=uvof(p+r*b); vec2 e=smoothstep(vec2(0),vec2(.08),uv)*smoothstep(vec2(0),vec2(.08),1.0-uv); hit=e.x*e.y*(1.0-t/6.0);
      vec2 j=(1.0+rough*14.0)/u_px; last=.25*(texture(u_scene,uv+j).rgb+texture(u_scene,uv-j).rgb+texture(u_scene,uv+j*vec2(1,-1)).rgb+texture(u_scene,uv-j*vec2(1,-1)).rgb); return lin(last); }
    st*=1.09; t+=st; } return vec3(0); }
/* Thin blood stays crimson, depth turns nearly black, dried it is brown: the same blood as k_gore_cs. `light` is what falls on it. */
vec3 film(vec3 base,float mm,float wet,float fresh,vec3 light){
  vec3 T=exp(-mm*mix(vec3(18.0,38,36),vec3(13.0,36,34),fresh)), S=mix(mix(vec3(.082,.0135,.0082),vec3(.030,.0064,.0046),smoothstep(.05,.60,mm)),mix(vec3(.165,.0040,.0034),vec3(.042,.0013,.0013),smoothstep(.03,.50,mm)),fresh);
  light=mix(light,vec3(lum(light)),.75); return base*T*mix(.84,.95,wet)+S*light*(1.0-T.g); }
void main(){
  vec3 src=texture(u_scene,v_uv).rgb; float sz=sceneZ(v_uv); vec3 c=lin(src); o_mat=vec4(0);
  if(u_debug>0){ o=u_debug==1?vec4(vec3(fract(sz)),1):u_debug==2?vec4(texture(u_m,v_uv).rga,1):u_debug==3?vec4(texture(u_fluid,v_uv).rgb*vec3(.2,.5,1),1):vec4(texture(u_mist,v_uv).rrr*4.0+vec3(src*.2),1); return; }
  if(sz<=.001){ o=vec4(src,1); return; }
  bool changed=false; vec3 lev=vec3(-1); vec4 m=texture(u_m,v_uv); vec3 P=vpos(v_uv,sz), V=normalize(P); float show=shown();
  if(m.a>.5){ lev=max(level(v_uv,30.0/u_px.y),min(bodies(),vec3(.6))*.16); float mm=m.r*1.6, wet=m.g, rough=mix(.66,.045,wet)+m.b*.24; vec4 nf=texture(u_n,v_uv); vec3 N=normalize(nf.xyz*2.0-1.0), n=normalize(u_view*N); if(dot(n,V)>0.0) n=normalize(n-1.02*dot(n,V)*V); N=n*u_view;
    float skinZ=-texelFetch(u_solid,ivec2(gl_FragCoord.xy),0).r;
    if(skinZ>0.0) rough=max(rough,.32+.12*m.b);
    vec3 s,g,t; lamps(N,u_eye+vpos(v_uv,skinZ>0.0?skinZ:sz)*u_view,rough,vec3(.3,.1,.08),s,g,t); c=film(c,mm,wet,nf.a,lev*(.35+.65*lum(s)));
    if(skinZ>0.0){      /* broad lamp highlights on the moving film, without screen-space reflection noise */
      vec3 shine=(g*.75+.018)*lev*wet;
      c+=shine/(1.0+shine*6.0)*(u_lit>.5?.45:1.0);
    } else if(u_lit<.5||wet>.05){ float F=.03+.97*pow(1.0-clamp(-dot(n,V),0.0,1.0),5.0); vec3 R=reflect(V,n); float hit; vec3 rc=wet>.12?reflect_scene(P+n*.012,R,rough,hit):vec3(hit=0.0);
      vec3 env=mix(lev*.22*(.35+.9*max(R.y,0.0)),rc,hit); c+=(env*F*(1.0-rough*.6)+g*lev*.9)*wet*(u_lit>.5?.45:1.0); }
    o_mat=vec4((1.0-exp(-mm*32.0))*.9,wet,rough,1); changed=true; }
  float cut=texture(u_flesh,v_uv).a; if(cut>.003){ o_mat=max(o_mat,vec4(cut,cut*.8,.25,cut)); changed=true; }
  /* in-flight liquid */
  vec2 e=1.0/u_px; vec4 f=texture(u_fluid,v_uv), s1=texture(u_fluid,v_uv+vec2(e.x,0)),s2=texture(u_fluid,v_uv-vec2(e.x,0)),s3=texture(u_fluid,v_uv+vec2(0,e.y)),s4=texture(u_fluid,v_uv-vec2(0,e.y));
  float cov=clamp(f.g*.72+.07*(s1.g+s2.g+s3.g+s4.g),0.0,1.0);
  if(cov>.01){ vec4 a=f*2.0+s1+s2+s3+s4; if(lev.x<0.0) lev=level(v_uv,60.0/u_px.y); vec3 L=max(max(vec3(lum(lev))*.7+lev*.45,min(bodies(),vec3(.9))*.42),vec3(.24)*show);              /* liquid in the air catches light the walls do not */
    float mm=clamp(a.r/6.0,0.0,14.0), z=u_near+a.b/max(a.a,1e-6); vec2 x=(texture(u_fluidn,v_uv).rg*2.0+texture(u_fluidn,v_uv+vec2(e.x,0)).rg+texture(u_fluidn,v_uv-vec2(e.x,0)).rg+texture(u_fluidn,v_uv+vec2(0,e.y)).rg+texture(u_fluidn,v_uv-vec2(0,e.y)).rg)/max(a.a,1e-6);
    x*=min(1.0,.97/max(length(x),1e-3)); vec3 n=vec3(x,-sqrt(1.0-dot(x,x))), Q=vpos(v_uv,clamp(z,.1,sz)), E=normalize(Q), N=n*u_view, W=u_eye+Q*u_view; vec3 s,g,t; lamps(N,W,.10,vec3(.5,.12,.09),s,g,t);
    vec3 behind=lin(texture(u_scene,v_uv+n.xy*.010*min(mm,3.0)/max(z,.6)).rgb);                                                /* bent on the way through */
    vec3 T=exp(-mm*vec3(2.1,19.0,17.0)), d=behind*T*mix(vec3(1),vec3(.95,.55,.5),1.0-T.g);
    float body=smoothstep(.4,8.0,mm); d+=mix(vec3(.27,.0070,.0058),vec3(.080,.0015,.0015),body)*(1.0-T.g)*(s*mix(.85,1.15,body)+mix(.22,.05,body))*L;   /* thin: crimson; deep: nearly black, shaped by its light */
     d+=vec3(.42,.008,.005)*t*L*exp(-mm*.8)*(1.0-T.g);     /* lit from behind it glows */
    float F=.03+.97*pow(1.0-clamp(-dot(n,E),0.0,1.0),5.0); vec3 R=reflect(E,n), env=mix(L*.22*(.4+.8*max(R.y,0.0)),lin(texture(u_scene,clamp(v_uv+R.xy*vec2(.14*u_px.y/u_px.x,.18),.002,.998)).rgb),.55);
    { float up=(R*u_view).y; d+=L*(.12*pow(clamp(up,0.0,1.0),3.0)+.60*smoothstep(.80,.96,up))*smoothstep(.4,3.0,mm)*cov*cov; }      /* whatever is bright overhead */
    d+=env*F*mix(1.2,2.0,body)+g*L*mix(.45,4.2,smoothstep(.3,4.0,mm));      /* a sheet shines, a speck hardly */
     c=mix(c,d,cov); o_mat=max(o_mat,vec4(cov,cov*.8,.15,cov)); changed=true; }
  /* mist, front to back up to the surface */
  float tr=1.0; vec3 ms=vec3(0);
  for(int i=0;i<8;i++){ float z=mix(u_range.x,u_range.y,(float(i)+.5)/8.0); float in_front=clamp((sz-z)/((u_range.y-u_range.x)/8.0)+.5,0.0,1.0); if(in_front<=0.0) break;
    vec2 t=(vec2(i%4,i/4)+clamp(v_uv,.004,.996))/vec2(4,2); vec2 q=texture(u_mist,t).rg; float d=q.r*in_front; if(d<.0005) continue;
    float a=1.0-exp(-d*.75); if(lev.x<0.0) lev=level(v_uv,60.0/u_px.y); ms+=tr*a*haze(clamp(q.g/max(q.r,1e-5),-1.0,1.0))*(lev*.33+.004*show); tr*=1.0-a; }
  tr=max(tr,.55);                                              /* never hides a face */
  if(tr<.999){ c=c*tr+ms; changed=true; }
  if(u_fire.w>.01){ vec3 e=embers(u_eye,vpos(v_uv,1.0)*u_view,sz,2.0/(u_px.y*u_scale.y)); if(e.r>.004){ c+=e*2.2*show; changed=true; } }
  /* a kill close by reaches the lens: small clear beads that bend the picture, most of them near the edge */
  if(u_lens.x>.003){ vec2 p=vec2(v_uv.x*u_px.x/u_px.y,v_uv.y); float ar=u_px.x/u_px.y, T=0.0, hi=0.0; vec2 bend=vec2(0);
    for(int i=0;i<34;i++){ vec2 h=vec2(h21(vec2(float(i),u_lens.z)),h21(vec2(u_lens.z,float(i)+.5))); if(h21(h+6.0)>u_lens.w) continue; float big=pow(h21(h+2.2),7.0), r=.0013+.0125*big; vec2 at=(h-.5)*vec2(ar,1.0), m=normalize(at+1e-4); at+=m*.16*(1.0-smoothstep(.0,.42,length(at)))+vec2(.5*ar,.5); at.y-=.035*big*u_lens.y*u_lens.y;
      vec2 d=(p-at)/r; if(dot(d,d)>5.0) continue; d.y*=d.y>0.0?.62:1.0; float l=length(d)*(1.0+.34*(vnoise(d*1.4+h*40.0)-.5))+.10*(vnoise(d*4.0+h*90.0)-.5); if(l>=1.0) continue; float H=sqrt(1.0-l*l); T=max(T,H*(.45+150.0*r)); bend=-d*r*(1.6-H); hi=max(hi,smoothstep(.975,.998,dot(normalize(vec3(d,H*1.2)),normalize(vec3(-.42,.62,.66))))); }
    if(T>.002){ if(lev.x<0.0) lev=level(v_uv,60.0/u_px.y); float k=min(1.0,u_lens.x*1.2); vec3 b=lin(texture(u_scene,clamp(v_uv+bend*vec2(1.0/ar,1.0)*2.2,.001,.999)).rgb), G=exp(-T*vec3(1.3,5.0,4.7));
      vec3 e=b*G+vec3(.095,.0018,.0015)*(1.0-G.g)*max(max(lev,bodies()*.5),vec3(.18)*show)+vec3(hi)*.45*show; c=mix(c,e,smoothstep(0.0,.22,T)*k*.92); o_mat=max(o_mat,vec4(k*smoothstep(0.0,.10,T))); changed=true; } }
  o=vec4(changed?enc(c):src,1);
})";

/* --- compute (4.3) -------------------------------------------------------- */
static const char k_emit_cs[] = R"(#version 430 core
layout(local_size_x=64) in; struct P{ vec4 p; vec4 v; }; layout(std430,binding=0) buffer B{ P a[]; };
uniform uint u_first,u_count,u_cap,u_seed; uniform vec4 u_pos; uniform vec4 u_dir; uniform vec4 u_n; uniform vec4 u_prm; uniform int u_shape;
uint h(uint x){ x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; return x^(x>>16); }
float r(inout uint s){ s=h(s+0x9e3779b9u); return float(s>>8)/16777216.0; }
void main(){ uint i=gl_GlobalInvocationID.x; if(i>=u_count) return; uint s=h(u_seed^(i*2654435761u));
  vec3 d=normalize(u_dir.xyz), n=normalize(u_n.xyz); vec3 t=normalize(abs(d.y)<.9?cross(d,vec3(0,1,0)):cross(d,vec3(1,0,0))), b=cross(d,t);
  float th=6.2831853*r(s), c=sqrt(r(s))*u_dir.w; vec3 o;
  if(u_shape==1) o=normalize(d+vec3(-d.z,0,d.x)*(r(s)*2.0-1.0)*1.3+vec3(0,(r(s)-.5)*.3,0));          /* fan */
  else if(u_shape==2) o=normalize(vec3(d.x*.25,1.0,d.z*.25)+(t*cos(th)+b*sin(th))*c*.5);                 /* rising */
  else if(u_shape==3) o=normalize(d+vec3(0,(r(s)*2.0-1.0)*.8,0)+(t*cos(th))*c*.12);                     /* sheet */
  else if(u_shape==4) o=normalize(n*.5+vec3(cos(th),r(s)*.9,sin(th)));                                   /* radial */
  else if(u_shape==5) o=normalize(vec3(cos(th),.12+.3*r(s),sin(th)));                                    /* ring */
  else o=normalize(d+(t*cos(th)+b*sin(th))*c);
  float q=r(s), sp=u_prm.x*(.35+1.15*q*q); uint k=(u_first+i)%u_cap;
  a[k].p=vec4(u_pos.xyz+o*.02*r(s),u_prm.y*(.5+r(s))); a[k].v=vec4(o*sp,u_prm.z*(.5+.9*r(s))); })";
static const char k_step_cs[] = R"(#version 430 core
layout(local_size_x=128) in; struct P{ vec4 p; vec4 v; }; layout(std430,binding=0) buffer B{ P a[]; };
layout(std430,binding=1) readonly buffer W{ vec4 w[]; };        /* plane, origin+w, u, v+h */
uniform float u_dt; uniform int u_planes; uniform uint u_n; uniform float u_drag;
void main(){
  uint i=gl_GlobalInvocationID.x; if(i>=u_n||a[i].v.w<=0.0) return;
  vec3 p=a[i].p.xyz, v=a[i].v.xyz; float life=a[i].v.w;
  float drag=exp(-u_drag*u_dt*(1.0+.0006/max(a[i].p.w,1e-5)));
  /* Unit plane normals, drag <= 1. Even at the largest speed gravity can
   * give this drop, planes beyond this distance cannot be crossed this tick.
   * Keep the original plane order and all eight swept tests inside the bound. */
  float span=8.0*u_dt, reach=span*(length(v)+9.81*span)+.001;
  uvec2 planes=uvec2(0);
  for(int k=0;k<u_planes;k++){
    vec4 n=w[k*4];
    if(abs(dot(n.xyz,p)-n.w)<=reach) planes[k>>5]|=1u<<(k&31);
  }
  for(int step_=0;step_<8;step_++){
    life-=u_dt; v.y-=9.81*u_dt; v*=drag; vec3 q=p+v*u_dt;
    uvec2 left=planes;
    while((left.x|left.y)!=0u){
      int word=left.x!=0u?0:1;
      int k=word*32+findLSB(left[word]); left[word]&=left[word]-1u;
      vec4 n=w[k*4]; float d0=dot(n.xyz,p)-n.w,d1=dot(n.xyz,q)-n.w;
      if(d0>=0.0&&d1<0.0){
        vec4 o=w[k*4+1],u=w[k*4+2],t=w[k*4+3];
        vec3 h=mix(p,q,d0/(d0-d1))-o.xyz; float s=dot(h,u.xyz),r=dot(h,t.xyz);
        if(s>=0.0&&r>=0.0&&s<=o.w&&r<=t.w){ life=0.0; break; }
      }
    }
    p=q; if(p.y<-4.0) life=0.0; if(life<=0.0) break;
  }
  a[i].p.xyz=p; a[i].v=vec4(v,life);
})";
/* Position-based fluid for the dense core, at most 2048. Pass 4 lists up to 47
 * neighbours each; the other passes walk that list instead of every pair. */
static const char k_pbf_cs[] = R"(#version 430 core
layout(local_size_x=64) in; struct P{ vec4 p; vec4 v; }; layout(std430,binding=0) buffer B{ P a[]; }; layout(std430,binding=2) buffer Q{ vec4 q[]; };
layout(std430,binding=1) readonly buffer W{ vec4 w[]; }; layout(std430,binding=3) buffer L{ uint l[]; };
uniform float u_dt; uniform int u_pass; uniform int u_planes; uniform uint u_n;
const float H=.052, R0=1.0; float W6(float r2){ float x=max(0.0,H*H-r2)/(H*H); return x*x*x; }
/* For each 32 consecutive particles keep a mask per axis and 10 cm bin.
 * A neighbour within 7.02 cm can only be in the same or an adjacent bin.
 * Folding distant bins together only creates extra distance tests. */
shared uint bins[96];
uvec3 cellOf(vec3 p){ return uvec3(ivec3(floor(p*10.0))&15)+uvec3(0,16,32); }
void predict(uint i){
  uint lane=gl_LocalInvocationID.x;
  for(uint k=lane;k<96u;k+=64u) bins[k]=0u;
  barrier();
  if(i<u_n){
    uint src=u_n+i, vel=2u*u_n+i;
    if(a[i].v.w<=0.0){ q[i]=q[src]=vec4(0,-99,0,0); q[vel]=vec4(0); }
    else {
      vec3 v=a[i].v.xyz; v.y-=9.81*u_dt; v*=exp(-.35*u_dt);
      vec3 p=a[i].p.xyz+v*u_dt;
      q[vel]=vec4(v,a[i].v.w); q[i]=vec4(p,0);
      uvec3 cell=cellOf(p);
      for(int axis=0;axis<3;axis++)
        atomicOr(bins[(lane/32u)*48u+cell[axis]],1u<<(lane&31u));
    }
  }
  barrier();
  // Expand the search by one bin on either side once for all queries.
  uint base=48u*u_n+96u*gl_WorkGroupID.x;
  for(uint k=lane;k<96u;k+=64u){
    uint row=k&~15u;
    l[base+k]=bins[k]|bins[row+((k+15u)&15u)]|bins[row+((k+1u)&15u)];
  }
}
void neighbours(uint i){
  const float R=H*1.35;
  vec3 p=q[i].xyz; uvec3 cell=cellOf(p); uint count=0u;
  // Visit candidates in exactly the original cyclic order, even at the cap.
  for(uint part=0u;part<2u;part++){
    uint begin=part==0u?i+1u:0u, end=part==0u?u_n:i;
    for(uint j=begin&~31u;j<end&&count<47u;j+=32u){
      uint base=48u*u_n+(j/32u)*48u;
      uint mask=l[base+cell.x]&l[base+cell.y]&l[base+cell.z];
      if(j<begin) mask&=0xffffffffu<<(begin-j);
      if(end-j<32u) mask&=(1u<<(end-j))-1u;
      while(mask!=0u&&count<47u){
        uint at=j+uint(findLSB(mask)); mask&=mask-1u;
        vec3 e=p-q[at].xyz;
        if(dot(e,e)<R*R){ count++; l[count*u_n+i]=at; }
      }
    }
  }
  l[i]=count;
}
void main(){ uint i=gl_GlobalInvocationID.x;
  // All lanes, including padding in the last group, reach both barriers.
  if(u_pass==0){ predict(i); return; }
  if(i>=u_n) return;
  uint src=u_n+i, vel=2u*u_n+i;
  if(a[i].v.w<=0.0){ if(u_pass==4) l[i]=0u; return; }
  if(u_pass==4){ neighbours(i); return; }
  uint cnt=l[i];
  if(u_pass==1){ float d=1.0; vec3 g=vec3(0); float g2=0.0; for(uint k=1u;k<=cnt;k++){ uint j=l[k*u_n+i]; vec3 e=q[i].xyz-q[j].xyz; float r2=dot(e,e); if(r2<H*H){ d+=W6(r2); if(r2>1e-9){ float x=(H*H-r2)/(H*H); vec3 m=-6.0*x*x*e/(H*H); g+=m; g2+=dot(m,m); } } }
    float C=d/6.0/R0-1.0; q[src]=vec4(q[i].xyz,C>0.0?-C/((g2+dot(g,g))/36.0+60.0):-C*.0006); return; }                                          /* lambda; slight cohesion */
  if(u_pass==2){ vec3 d=vec3(0); for(uint k=1u;k<=cnt;k++){ uint j=l[k*u_n+i]; vec3 e=q[src].xyz-q[u_n+j].xyz; float r2=dot(e,e); if(r2<H*H&&r2>1e-9){ float x=(H*H-r2)/(H*H); d+=(q[src].w+q[u_n+j].w)*(-6.0*x*x*e/(H*H))/6.0; } }
    float len=length(d); if(len>.012) d*=.012/len; vec3 n=q[src].xyz+d;
    for(int k=0;k<u_planes;k++){ vec4 m=w[k*4],o=w[k*4+1],u=w[k*4+2],t=w[k*4+3]; float s=dot(m.xyz,n)-m.w-.006; if(s<0.0&&s>-.25&&dot(m.xyz,a[i].p.xyz)-m.w>-.02){ vec3 h=n-o.xyz; float x=dot(h,u.xyz),y=dot(h,t.xyz); if(x>=0.0&&y>=0.0&&x<=o.w&&y<=t.w) n-=m.xyz*s; } }
    q[i].xyz=n; return; }
  vec3 nv=(q[i].xyz-a[i].p.xyz)/u_dt, x=vec3(0); float ws=0.0; for(uint k=1u;k<=cnt;k++){ uint j=l[k*u_n+i]; vec4 other=q[2u*u_n+j]; if(other.w<=0.0) continue; vec3 e=q[i].xyz-q[j].xyz; float m=W6(dot(e,e)); x+=m*(other.xyz-q[vel].xyz); ws+=m; }
  nv+=.10*x/max(ws,1.0); float s=length(nv); if(s>12.0) nv*=12.0/s; bool rest=q[i].y<.03&&s<.35; a[i].p.xyz=q[i].xyz; a[i].v=vec4(nv,a[i].v.w-u_dt*(rest?6.0:1.0)); })";
