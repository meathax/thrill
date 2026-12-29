/* GLSL for tk_light_effects.inc: fire, sparks, lightning and smoke, each on its own card
 * in the room. Follows k_common, k_lights, k_trace, k_probe and k_flame. Light units as seen on
 * the screen: 1 is what a white wall in full light shows; k_spray_fs scales them to the exposure. */

/* rgba: light that is added (already times its cover), and how much of what lies behind it hides */
static const char k_fx_vs[] = R"(
struct Fx{ vec4 at,ax,ay,rgb,more; };      /* place, what it is | half a side to the right and up, metres in w | colour, strength | age 0..1, seed, how deep it is, how large the game has it */
layout(std430,binding=5) readonly buffer XB{ Fx fx[]; };
out vec2 v_q; out vec3 v_w,v_c; flat out int v_i; flat out vec3 v_lit,v_from;
/* Smoke is lit by the lamps of the room: once per card. */
void light(vec3 p,bool share,out vec3 all,out vec3 from){ all=room(p,vec3(0,1,0))+room(p,vec3(0,-1,0))*.5+u_ambient; from=vec3(0,.02,0); float whole=1e-4,got=1e-4; for(int i=0;i<u_nlights;i++){ vec3 l; float r; vec3 e=lightE(lights[i],p,l,r); float m=lum(e); if(m<.02) continue; whole+=m; if(trace(p,l,.05,max(r-lights[i].p.w-.05,.01),true).tri>=0) continue; got+=m; all+=e; from+=l*m; } from=dot(from,from)>1e-12?normalize(from):vec3(0,1,0); if(share) all=vec3(got/whole); }
void main(){ v_i=gl_VertexID/6; int k=gl_VertexID%6; vec2 c=vec2(k==1||k==2||k==4?1.0:-1.0,k==2||k==4||k==5?1.0:-1.0); Fx f=fx[v_i]; int k2=int(f.at.w+.5); v_c=vec3(0);
  if(k2==12||k2==19){ int n=k==3?2:k==4?1:k==5?3:k; vec4 b=n==0?vec4(f.at.xyz,f.ax.w):n==1?vec4(f.ax.xyz,f.ay.w):n==2?vec4(f.ay.xyz,f.rgb.w):vec4(f.rgb.xyz,f.more.x); uint h=uint(b.w+.5); v_w=b.xyz; v_c=k2==19?vec3((n&1)==0?f.ax.w:f.ay.w):vec3(h>>16,h>>8&255u,h&255u)/255.0; v_q=vec2(n&1,n>>1); v_lit=vec3(0); v_from=vec3(0,1,0); gl_Position=u_vp*vec4(v_w,1); return; }
  c*=k2==1||k2==7?2.0:1.0; v_q=c*vec2(f.ax.w,f.ay.w); bool solid=k2==9||k2==10; v_w=solid?f.at.xyz+(normalize(u_cam[0])*c.x+normalize(u_cam[1])*c.y)*f.more.w:f.at.xyz+f.ax.xyz*c.x+f.ay.xyz*c.y; v_lit=vec3(0); v_from=vec3(0,1,0); if(k2==1||k2==2||k2==17||solid) light(f.at.xyz,solid,v_lit,v_from);
  if(k2==4){ float n=0.0; for(int i=0;i<fx.length();i++) if(int(fx[i].at.w+.5)==4){ vec3 d=fx[i].at.xyz-f.at.xyz; n+=(1.0-smoothstep(.3,.9,length(d))); } v_lit=vec3(pow(3.0/max(n,3.0),.75)); }      /* many bolts on one body: each weaker, so the strands stay apart */
  gl_Position=u_vp*vec4(v_w,1); })";

static const char k_fx_shapes[] = R"(
float g_dense;      /* pixels to a metre where this is */
float x21(vec2 p){ vec3 a=fract(p.xyx*.1031); a+=dot(a,a.yzx+33.33); return fract((a.x+a.y)*a.z); }
float vno(vec2 p){ vec2 i=floor(p),f=fract(p); f=f*f*f*(f*(f*6.0-15.0)+10.0); return mix(mix(x21(i),x21(i+vec2(1,0)),f.x),mix(x21(i+vec2(0,1)),x21(i+vec2(1,1)),f.x),f.y); }
mat2 turn(float a){ float c=cos(a),s=sin(a); return mat2(c,s,-s,c); }
float fbm5(vec2 p){ float v=0.0,a=.5; mat2 m=turn(.63)*2.03; for(int i=0;i<5;i++){ v+=a*vno(p); p=m*p+7.3; a*=.5; } return v/.97; }
/* What glows at t (0 cold red .. 1 white hot): metal and soot. */
vec3 heat(float t){ return vec3(1.0,.035,.002)*smoothstep(0.0,.30,t)*.7+vec3(1.0,.30,.035)*smoothstep(.12,.62,t)*2.6+vec3(1.0,.78,.44)*smoothstep(.50,1.0,t)*11.0; }
/* Burning gas: blood red where it tears off, orange, and a white-hot heart. */
vec3 blaze(float e){ return vec3(1.0,.075,.006)*smoothstep(.01,.30,e)*.62+vec3(1.0,.34,.035)*smoothstep(.16,.85,e)*1.30+vec3(1.0,.58,.16)*smoothstep(.85,2.4,e)*1.7; }
/* How far q is from the way from a to b, and in u where along it. */
float seg(vec2 q,vec2 a,vec2 b,out float u){ vec2 e=b-a; u=clamp(dot(q-a,e)/max(dot(e,e),1e-8),0.0,1.0); return length(q-a-e*u); }
/* Tongues of the simulated fire, one behind the other. q: metres from the middle of its foot; w, h: half the width and the height of what the game shows. */
vec4 fire(vec2 q,float w,float h,float s,float t,float k){ vec3 L=vec3(0); float T=1.0; vec2 sway=vec2(noise3(vec3(q*vec2(4.6,3.0)-vec2(0,t*2.4),s*3.1)),noise3(vec3(q*vec2(11.0,7.0)-vec2(3.0,t*4.4),s*3.1+5.0)))-.5;
  float rag=-1.0;
  for(int j=0;j<4;j++){ float f=float(j),a=x21(vec2(s,f+1.0)),b=x21(vec2(f+3.0,s)),side=j==0?.16*(a-.5):j==1?-.42-.22*a:j==2?.42+.22*a:.5*(a-.5),tall=h*(j==0?1.10+.35*b:j==3?.55+.2*b:.70+.40*a),wide=tall*(j==3?.68:.50+.14*b); vec2 p=vec2(q.x-w*side,q.y); p.x+=(sway.x*.10+sway.y*.035)*h*smoothstep(0.0,.6,p.y/h);
    vec2 u=vec2(p.x/wide*(b>.5?1.0:-1.0)+.5,p.y/tall+.012); if(u.x<=0.0||u.x>=1.0||u.y<=0.0||u.y>=1.0) continue;
    float e=max(gas(u,t*30.0*(1.0+.16*a)+a*64.0,max(0.0,log2(u_loop.y/wide/max(g_dense,1.0))))-.012,0.0)*smoothstep(0.0,.10,min(u.x,1.0-u.x))*(1.0-smoothstep(.85,1.0,u.y))*smoothstep(-.01,.05*h,q.y+.02*sin(q.x*40.0+s)*h)*k; if(e<=.002) continue; if(rag<0.0) rag=noise3(vec3(q.x*15.0+sway.x*5.0,q.y*6.5-t*7.5,s+t*1.3))*.64+noise3(vec3(q.x*37.0+sway.y*7.0,q.y*16.0-t*15.0,s*2.0+t*2.0))*.36; e*=.34+1.30*smoothstep(.24,.72,rag+.24*e); if(h>.5) e*=smoothstep(.02,.20,q.y/h+(rag-.5)*.22); L+=T*blaze(e*1.35); T*=1.0-.54*(1.0-exp(-e*2.2)); }
  return vec4(L,1.0-T); }
float g_tight(float d,float w){ return exp(-d*d/(w*w)); }
/* The blow lands: a white-hot star torn open along the way the blow went, sparks and grit thrown on that way, dirt knocked loose. Bright for three pictures of the game, then only what flies.
 * q: metres from where it hit. a: age 0..1, R: how far it gets, way: where the blow went as the card shows it, none: any way. What a pixel is too far from is left out before anything dear is worked out. */
/* The film greys stone that a torch lights, but leaves effects alone: in the raw light dust and smoke glow like embers. */
vec3 dusty(vec3 l){ return mix(vec3(dot(l,vec3(.30,.55,.15))),l,.4); }
vec4 x24(vec2 p){ vec4 a=fract(p.xyxy*vec4(.1031,.1030,.0973,.1099)); a+=dot(a,a.wzxy+33.33); return fract((a.xxyz+a.yzzw)*a.zywx); }
vec4 burst(vec2 q,float R,float a,float s,vec3 lit,vec3 to_){ vec2 way=to_.xy; float wet=to_.z; float edge=(1.0-smoothstep(2.2,2.7,max(abs(q.x),abs(q.y))/R)); if(edge<=0.0) return vec4(0); float r=length(q),px=1.0/max(g_dense,1.0),f=exp(-a*a*70.0),A=length(way)>.15?atan(way.y,way.x):6.2832*x21(vec2(s,3.1)),u; vec2 to=vec2(cos(A),sin(A)); vec3 L=vec3(0); vec4 D=vec4(0);
  vec2 c=q-to*R*.55*(1.0-exp(-a*4.0)); float rr=R*(.34+1.15*(1.0-exp(-a*5.0))),rc=length(c),d=1.34-rc/rr; if(a>.02&&d>-.75&&wet<.5){ vec2 p=c/R*1.9+s*7.0; d+=(fbm5(p-c/(rc+1e-4)*a*1.6)-.5)*3.1; if(d>0.0){ float m=.62*vno(p*2.5+d)+.38*vno(p*5.6-d); d=sat(d+(m-.5)*1.7-.5); d=d*d*(3.0-2.0*d)*exp(-a*3.2)*.80*smoothstep(.02,.09,a); D=vec4((lit*vec3(.120,.090,.066)*(.08+2.3*m*m)+vec3(1.0,.16,.02)*f*.7*exp(-r/(R*.30)))*d,d); } }
  if(f>.004&&r<R*2.3){ float open_=.50+.50*smoothstep(0.0,.075,a); for(int i=0;i<13;i++){ vec4 h=x24(vec2(float(i),s)); float l=R*(i<5?.50+1.75*h.x*h.x:i<8?.34+.42*h.x:.14+.34*h.x)*open_,k=h.y-.5,x; if(r>l) continue; float an=i<5?A+k*.85:i<7?A+(i==5?1.45:-1.45)+k*.7:i==7?A+3.1416+k*.5:6.2832*h.y; vec2 e=vec2(cos(an),sin(an)); x=dot(q,e); if(x<=0.0) continue; float t=x/l,w=max(R*(i<5?.036:.026)*(1.0-t)*(.30+.70*smoothstep(0.0,.25,t)),px*.5),y=dot(q,vec2(-e.y,e.x)); L+=(vec3(1.0,.70,.33)*g_tight(y,w)*11.0*f*f+vec3(1.0,.15,.015)*exp(-abs(y)/(w*2.2))*1.7*f)*(1.0-t); }
    vec2 g=vec2(dot(q,to),dot(q,vec2(-to.y,to.x))); L+=vec3(1.0,.90,.70)*exp(-(g.x*g.x*1.7+g.y*g.y*.62)/(R*R*.0060))*28.0*f*f+vec3(1.0,.17,.018)*(2.2*exp(-r/(R*.10))+.34*exp(-r/(R*.34)))*f; }
  float b=a+.012,all=R*11.4*b/(1.0+1.42*b)+R*2.3*a*a+max(.05,px*4.4); if(r<all) for(int i=int(44.0*wet);i<60;i++){ vec4 h=x24(vec2(float(i)+.7,s)); float life=.20+.75*h.w*sqrt(h.w); if(a>life) continue; vec4 k=x24(vec2(s+5.3,float(i))); float g=k.x+h.x-1.0,v=R*(i<44?1.2+7.2*h.y*h.y*(1.0-.6*abs(g)):.6+3.0*h.y*h.y)*1.25,drag=2.3+2.6*h.z,t0=max(b-.050-.075*h.y,0.0),l1=v*b/(1.0+.62*drag*b),l0=v*t0/(1.0+.62*drag*t0),fall=R*2.3*a*a,w=max(.0018+.0042*k.y*k.y,px*.55),far_=w*8.0+fall+l1*.08; if(r>l1+far_||r<l0-far_) continue;
    float an=i<44?A+g*1.05:6.2832*h.x; vec2 dir=vec2(cos(an),sin(an)+.16),p1=dir*l1-vec2(0,fall),p0=dir*l0-vec2(0,R*2.3*t0*t0); float d=seg(q,p0,p1,u); w=max((.0018+.0042*k.y*k.y)*(.12+.88*u)*(1.0-.6*smoothstep(.75,1.0,u)),px*.55); if(d>w*8.0) continue;
    float c=1.0-a/life; L+=heat(min(1.0,c*1.35)*(.34+.66*u))*(g_tight(d,w)*2.3+.09*exp(-d/(w*2.2)))*(.45+.55*c)*(.30+.70*u); }
  if(wet<.5) for(int i=0;i<18;i++){ vec4 h=x24(vec2(float(i)+3.7,s+1.0)); float n=float(i),l=R*(.9+3.6*h.y)*(1.0-exp(-2.4*a))*.62,fall=R*3.4*a*a,z=.008+.030*h.x*h.z; if(abs(r-l)>l*.45+fall+z*1.6) continue; float an=i<13?A+(h.x-.5)*1.7:6.2832*h.x; vec2 o=vec2(cos(an),sin(an)+.42)*l-vec2(0,fall),p=q-o; if(dot(p,p)>z*z*2.5) continue; float hot=sat(.30-dot(p,normalize(o+1e-4))/z*.9); p=turn(an+a*(h.x-.5)*60.0)*p; float e=-z; for(int k=0;k<5;k++){ float b=float(k)*1.257+x21(vec2(n,float(k)+s))*.9; e=max(e,dot(p,vec2(cos(b),sin(b)))-z*(.42+.5*x21(vec2(float(k)+s,n)))); } e+=(vno(p/z*3.0+n)-.5)*z*.35;
    float k=sat(.5-e/px)*(1.0-smoothstep(.75,1.0,a)); D=mix(D,vec4(lit*vec3(.085,.055,.042)*(.25+1.6*vno(p/z*1.7+n*3.0)*step(-.1*z,p.x-p.y))+vec3(1.0,.24,.03)*hot*hot*exp(-a*7.0)*2.4,1),k); }
  return vec4(L+D.rgb,D.a)*edge; }
/* A puff: thick where it rolls, torn at the edge, lit from the side the lamp is on. */
vec4 puff(vec2 q,float R,float a,float s,float t,vec3 col,vec3 lit,vec2 to){ vec2 p=q/R; float r=length(p); if(r>1.25) return vec4(0);
  vec2 u=p*1.35+vec2(s*13.0,s*7.0-t*.23); vec2 w=vec2(fbm5(u+vec2(0,t*.11)),fbm5(u+vec2(5.2,1.3)-vec2(t*.09,0)))-.5; float n=fbm5(u*1.45+w*1.35); float d=sat((1.05-r*(.90+.10*sin(s*9.0))+(n-.5)*1.75)-.20-.42*a); d=d*d*(3.0-2.0*d); if(d<=.002) return vec4(0);
  float m=fbm5((u+to*.22)*1.45+w*1.35),sh=sat(.50+(n-m)*5.0); vec3 c=col*lit*mix(.16,1.45,sh*sh*(3.0-2.0*sh))*.44; float al=1.0-exp(-d*2.6); return vec4(c*al,al); }
/* A jagged thread between two ends of the card (left to right), new every few hundredths of a second. */
float way(float x,float s,float n){ float y=0.0,a=.5,f=2.6; for(int i=0;i<6;i++){ y+=a*(vno(vec2(x*f+s*3.7+float(i)*9.1,n*7.31+float(i)))-.5); a*=.54; f*=2.13; } return y; }
/* How far q is from a thread with a kink every dx; xy: along and across. */
float thread(vec2 q,float dx,float wide,float s,float n,float pin0,float pin1){ float i0=floor(q.x/dx),d=1e9; vec2 a=vec2(0); for(int i=-2;i<=3;i++){ float x=(i0+float(i))*dx; float in_=min(smoothstep(pin0,pin0+.35,x),smoothstep(pin1,pin1-.35,x)); vec2 b=vec2(x+(x21(vec2(i0+float(i),n+s))-.5)*dx*.7,way(x*1.1,s,n)*wide*in_); if(i>-2){ vec2 e=b-a; d=min(d,length(q-a-e*clamp(dot(q-a,e)/max(dot(e,e),1e-9),0.0,1.0))); } a=b; } return d; }
vec4 bolt(vec2 q,float len,float w,float s,float t,vec3 col){ float px=1.0/max(g_dense,1.0),n=floor(t*24.0+s*5.0),wide=w*2.4/len,big=.42+.75*pow(x21(vec2(s*1.7,n+4.0)),2.0); vec2 p=q/len; if(abs(p.x)>1.12) return vec4(0); float d=thread(p,.052,wide,s,n,-1.0,1.0)*len,c=max(.0062*big*(.55+.45*x21(vec2(floor(p.x*9.0),n))),px*.6),ends=(1.0-smoothstep(.98,1.10,abs(p.x))); vec3 deep=mix(col*col,vec3(.07,.27,1.0),.6);
  vec3 L=(exp(-d*d/(c*c))*mix(vec3(1.0),col,.06)*30.0+mix(vec3(1.0),col,.85)*2.4*exp(-d/(c*1.4))+deep*(3.4*exp(-d/(c*4.0))+.42*exp(-d/(w*.22))))*ends*(.22+.85*big);
  for(int k=0;k<5;k++){ float z=s+float(k)*2.9+1.7,x0=-.85+1.5*x21(vec2(z,n)),run=.18+.75*pow(x21(vec2(n,z)),2.0),lean=(x21(vec2(z,n+2.0))-.5)*3.4; vec2 o=vec2(x0,way(x0*1.1,s,n)*wide*min(smoothstep(-1.0,-.65,x0),(1.0-smoothstep(.65,1.0,x0)))),e=normalize(vec2(1.0,lean)),r=p-o; r=vec2(dot(r,e),dot(r,vec2(-e.y,e.x))); if(r.x<-.02||r.x>run) continue; float g=1.0-r.x/run,b=thread(vec2(r.x-1.0,r.y),.037,wide*.9,z,n,-1.0,2.0)*len,cb=max(.0026*g,px*.42); L+=g*(.3+.7*big)*(exp(-b*b/(cb*cb))*mix(vec3(1.0),col,.45)*9.0+deep*1.7*exp(-b/(cb*5.0))); }
  return vec4(L*(.55+.45*x21(vec2(n,s))),0); }
/* Where it strikes: a white knot, arcs that crawl out of it, and molten crumbs that drip from it. */
vec4 knot(vec2 q,float R,float s,float t,vec3 col){ float r=length(q),px=1.0/max(g_dense,1.0),n=floor(t*24.0+s*3.0),u; vec3 deep=mix(col*col,vec3(.07,.27,1.0),.6),L=vec3(1.0)*18.0*exp(-r*r/(R*R*.007))+col*2.4*exp(-r/(R*.12))+deep*.45*exp(-r/(R*.26));
  for(int k=0;k<8;k++){ float a=6.2832*(x21(vec2(float(k),n+s))); vec2 e=vec2(cos(a),sin(a)); float x=dot(q,e),l=R*(.30+1.15*pow(x21(vec2(n,float(k)+s)),2.0)); if(x<0.0||x>l) continue; float y=way(x/R*2.1,s+float(k),n)*R*.55*smoothstep(0.0,.12*R,x),d=abs(dot(q,vec2(-e.y,e.x))-y),c=max(.0028*(1.1-x/l),px*.5); L+=smoothstep(l,l*.6,x)*(exp(-d*d/(c*c))*mix(vec3(1),col,.25)*13.0+deep*2.0*exp(-d/(c*5.0))); }
  L*=.6+.4*x21(vec2(n,s+1.0));
  for(int k=0;k<12;k++){ float i=float(k),c=t*(1.5+1.2*x21(vec2(i,s)))+x21(vec2(s,i+2.0)),a=fract(c),m=mod(floor(c),251.0),h=x21(vec2(i+.3,m+s)),g=x21(vec2(m,i+.6)),b=max(a-.10,0.0); vec2 v=vec2(cos(6.2832*h),sin(6.2832*h)*.7+.35)*(.18+.75*g*g); float d=seg(q,v*b-vec2(0,.62*b*b),v*a-vec2(0,.62*a*a),u),w=max(.0028*(.25+.75*u)*(1.0-.5*a),px*.55); if(d<w*8.0) L+=heat((1.0-a)*(.4+.6*u))*(g_tight(d,w)*1.3+.06*exp(-d/(w*2.4)))*(1.0-smoothstep(.8,1.0,a)); }
  return vec4(L*(1.0-smoothstep(1.5,1.95,max(abs(q.x),abs(q.y))/R)),0); }
/* A body lands: dirt rolls outwards in a soft, torn band. As a fine bright line it was a hoop of neon. */
vec4 ring(vec2 q,float R,float a,vec3 col){ float r=length(q)/R,x=r-.84; if(x>.36||x<-.66) return vec4(0); vec2 e=q/R; float n=vno(e*(2.7-.9*a)-e/(r+1e-3)*a*.8+7.0)*.62+vno(e*(6.3-2.0*a)+3.0)*.38,g=exp(-x*x*(x>0.0?70.0:13.0)),d=g*g*(3.0-2.0*g)*smoothstep(.22,.80,n)*(1.0-a); return vec4(col*vec3(1.10,1.0,.84)*d*1.05,d*.30*sat(maxc(col)*8.0)); }
/* Sparks and flakes of ash that the heat lifts out of a fire. q: metres from the middle of the card, H: half its height, w: half as wide as the fire. */
vec4 embers(vec2 q,float w,float H,float s,float t){ vec3 L=vec3(0); float px=1.0/max(g_dense,1.0),u;
  for(int i=0;i<32;i++){ float n=float(i),c=t*(.24+.40*x21(vec2(n,s)))+x21(vec2(s,n+2.0)),ph=fract(c),m=floor(c); vec2 h=vec2(x21(vec2(n+.3,m)),x21(vec2(m,n+.6))); float a=6.2832*h.x,x0=(h.x*2.0-1.0)*w; if(abs(q.x-x0*(.7+.6*ph))>.30+.02*w||abs(q.y+H-.10-ph*2.0*H*(.55+.45*h.y))>.05+.06*H) continue; vec2 e[2]; for(int k=0;k<2;k++){ float p=max(ph-(k==0?.007+.020*h.y*h.y:0.0),0.0); e[k]=vec2(x0*(.7+.6*p)+sin(p*9.0+a)*.20*p+sin(p*31.0+a*3.0)*.045,-H+.10+p*2.0*H*(.55+.45*h.y)); }
    float d=seg(q,e[0],e[1],u),r=max((.0018+.0030*pow(x21(vec2(n,m+4.0)),3.0))*(.3+.7*u),px*.6); if(d>r*7.0) continue;
    float life=1.0-ph; L+=heat((.22+.50*life)*(.55+.45*u))*1.3*(g_tight(d,r)+.07*exp(-d/(r*2.0)))*min(1.0,life*1.6)*min(1.0,ph*12.0)*(.8+.2*sin(t*19.0+a*7.0)); }
  return vec4(L,0); }
/* Smoke with fire still under it: a dull red breath. */
vec4 wisp(vec2 q,float R,float a,float s,float t,float k){ vec2 p=q/R; float r=length(p); if(r>1.1) return vec4(0); float n=fbm5(p*1.7+vec2(s*13.0,s*7.0-t*1.1)); float d=(1.0-smoothstep(.15,1.05,r))*sat(n*2.2-.55); return vec4(vec3(1.0,.20,.03)*d*k*.30,0); }
/* A lamp of its own: light in dusty air. */
vec4 glow(vec2 q,float R,vec3 col){ float r=length(q)/R; if(r>=1.0) return vec4(0); float e=1.0-r*r; return vec4(col*(e*e*.22+.55*exp(-r*r*18.0)),0); }
)";

/* Links of a chain and pieces of a plait, solid: found along the ray, lit by every lamp. */
static const char k_fx_solid[] = R"(
float ndf(float nh,float a){ float d=(nh*a-nh)*nh+1.0; return a/(PI_*d*d); }
float chain(vec3 p,float h){ vec3 q=vec3(p.x,max(abs(p.y)-h*.50,0.0),p.z); return length(vec2(length(q.xy)-h*.34,q.z))-h*.135; }
float plait(vec3 p,float h){ float d=1e9,y=p.y/h*3.6; for(int i=0;i<3;i++){ float a=y+float(i)*2.0944; vec2 c=vec2(sin(a)*.34,sin(2.0*a)*.17)*h; d=min(d,length((p.xz-c)*vec2(1.0,1.1))-h*.20); } return max(d*.75,abs(p.y)-h*1.02); }
float solid(vec3 p,float h,int c){ return c==9?chain(p,h):plait(p,h); }
/* h: half the length of the piece */
vec4 piece(vec3 at,vec3 ax,vec3 ay,float R,int c,vec3 col,vec3 lit,float s,vec3 w,out float z){ vec3 az=cross(ax,ay),d=normalize(w-u_eye),o=u_eye-at; float h=c==9?R*.86:R*.80,t=max(dot(at-u_eye,d)-R*1.5,.05),near_=1e9; vec3 ro=vec3(dot(o,ax),dot(o,ay),dot(o,az)),rd=vec3(dot(d,ax),dot(d,ay),dot(d,az)); float px=1.0/max(g_dense,1.0),end=t+R*3.0,hit=t; z=0.0;
  float fat=c==9?0.0:min(px*.45,h*.16); for(int i=0;i<40;i++){ float e=solid(ro+rd*t,h,c)-fat;      /* far off the three strands close up to one rope, not to a row of dots */ if(e<near_){ near_=e; hit=t; } if(e<px*.15||t>end) break; t+=e; } float cov=sat(.5-(near_-px*.25)/px); if(cov<=.003) return vec4(0); vec3 p=ro+rd*hit; float e=max(px*.4,.0006); vec2 k=vec2(1,-1); vec3 gn=k.xyy*solid(p+k.xyy*e,h,c)+k.yyx*solid(p+k.yyx*e,h,c)+k.yxy*solid(p+k.yxy*e,h,c)+k.xxx*solid(p+k.xxx*e,h,c); vec3 n=dot(gn,gn)>1e-12?normalize(gn):vec3(0,1,0);
  vec3 N=ax*n.x+ay*n.y+az*n.z,P=u_eye+d*hit,V=-d; z=hit*dot(d,normalize(at-u_eye));
  float g=fbm5(p.xy*90.0+s*3.1),pit=fbm5(p.zy*210.0+s*7.0),rust=smoothstep(.50,.72,g+.25*(pit-.5)),wet=smoothstep(.56,.66,fbm5(p.xy*34.0+vec2(s*2.3,p.z*30.0)));
  vec3 base,f0; float ro_; if(c==9){ f0=mix(vec3(.50,.47,.44),vec3(.09,.045,.02),rust); base=vec3(.21,.075,.022)*rust; ro_=mix(.30+.20*pit,.85,rust); base=mix(base,vec3(.115,.0040,.0030),wet); f0=mix(f0,vec3(.04),wet); ro_=mix(ro_,.13,wet); } else { float strand=.65+.35*sin(p.y/h*46.0+p.x/h*30.0); base=col*strand; f0=vec3(.045); ro_=.34; }
  float a=min(ro_*ro_+.35*min(px/(h*(c==9?.135:.20)),2.0),1.0),nv=clamp(dot(N,V),.04,1.0);      /* a strand hardly wider than a pixel turns through all its normals inside it: a sheen, no sparks */ vec3 D=vec3(0),S=vec3(0); for(int i=0;i<u_nlights;i++){ vec3 l; float r; vec3 E=lightE(lights[i],P,l,r); if(lum(E)<1e-4) continue; float nl=sat(dot(N,l)); vec3 H=normalize(l+V); float A=clamp(a+.25*lights[i].p.w/r,0.0,1.0); D+=E*nl; S+=E*nl*(f0+(1.0-f0)*pow(1.0-sat(dot(V,H)),5.0))*min(ndf(sat(dot(N,H)),A*A)*(a*a)/(A*A)*PI_*.25/max(nv,.25),40.0); }
  vec3 I=room(P,N)+u_ambient,Rf=reflect(-V,N),Ir=room(P,Rf)+u_ambient; float ao=.45+.55*sat(dot(N,V)); vec3 L=(D*lit.x+I*ao)*base+S*lit.x+Ir*(f0+(1.0-f0)*pow(1.0-nv,5.0)*.6)*ao; return vec4(L*cov,cov); }
)";

static const char k_fx_fs[] = R"(
struct Fx{ vec4 at,ax,ay,rgb,more; }; layout(std430,binding=5) readonly buffer XB{ Fx fx[]; };
in vec2 v_q; in vec3 v_w,v_c; flat in int v_i; flat in vec3 v_lit,v_from; layout(location=0) out vec4 o; uniform sampler2D u_z,u_expo; uniform vec2 u_look;
/* The moment of the kill move (tk_light_rite_shaders.inc). Where nothing lies behind, the pillar keeps to its threads: outside the set stays black. */
vec4 rite(int c,Fx f,float z,float sz,bool none,vec2 to,out bool own){ own=c==14; float s=f.more.y,R=f.more.w; vec3 d=v_w-u_eye;
  if(c==13) return arc(v_q,R,f.ay.w,s,f.rgb.rgb)*f.rgb.a; if(c==15) return grain(v_q,R,f.rgb.g,f.rgb.r)*f.rgb.a;
  if(c==18) return hellfire(v_q+vec2(0,f.ay.w),R*.62,R*2.0,s,u_time,f.rgb.a,f.rgb.rgb); if(c==17) return puff(v_q,R,f.more.x,s,u_time,f.rgb.rgb,mix(vec3(lum(v_lit)),v_lit,1.0),to)*f.rgb.a;
  vec2 h0=u_eye.xz-f.at.xz, h=dot(h0,h0)>1e-10?normalize(h0):vec2(1,0); vec3 at=vec3(f.at.x-h.x*R*.98,0.0,f.at.z-h.y*R*.98), P=u_eye+d*(sz/z); bool him=!none&&P.y>.05&&length(P.xz-at.xz)<R*1.05; vec4 v=pillar(u_eye,d,at,R,s,none?1e3:sz/z,him,f.more.x,f.rgb.rgb,f.rgb.a); if(none) v.rgb=max(v.rgb-.05,0.0); return v; }
)";
static const char k_fx_main[] = R"(
uniform sampler2D u_flow;
uniform float u_flow_near;
void main(){ Fx f=fx[v_i]; float z=1.0/gl_FragCoord.w; float sz=texelFetch(u_z,ivec2(gl_FragCoord.xy*vec2(textureSize(u_z,0))/u_px),0).r; bool none=sz<=0.0; if(none) sz=60.0; g_dense=length(u_vp[1].xyz)*u_px.y*.5/max(z,.2);
  int c=int(f.at.w+.5); if(c==8&&none) discard;      /* a ring lies on something */
  // Stop the fire behind the body of liquid. Fine spray lets the light through.
  if((c==14||c==18)&&u_flow_near>0.0){
    vec4 flow=textureLod(u_flow,gl_FragCoord.xy/u_px,0.0);
    float depth=u_flow_near+flow.b/max(flow.a,1e-6);
    if(flow.g>.70&&flow.r>3.0&&depth>.05&&depth<sz){ sz=depth; none=false; }
  }
  float soft=sat((sz-z+f.more.z)/max(f.more.z,.01)); if(soft<=0.0&&c!=14) discard; vec4 v=vec4(0); float s=f.more.y,a=f.more.x,R=f.more.w,t=u_time;
  vec2 to=vec2(0,1); if(c==2||c==17){ vec3 ux=dot(f.ax.xyz,f.ax.xyz)>1e-12?normalize(f.ax.xyz):vec3(1,0,0), uy=dot(f.ay.xyz,f.ay.xyz)>1e-12?normalize(f.ay.xyz):vec3(0,1,0); to=vec2(dot(v_from,ux),dot(v_from,uy)); }
  if(c==0) v=fire(v_q+vec2(0,f.ay.w),R*.66,R*2.0,s,t,f.rgb.a); else if(c==1) v=burst(v_q,R*1.15,a,s,dusty(v_lit)*expose(texelFetch(u_expo,ivec2(0),0),u_look)/1.7,f.rgb.rgb)*f.rgb.a; else if(c==2) v=puff(v_q,R,a,s,t,f.rgb.rgb,dusty(v_lit),to)*f.rgb.a; else if(c==3) v=glow(v_q,R,f.rgb.rgb*f.rgb.a); else if(c==4) v=bolt(v_q,f.ax.w/1.1,f.ay.w,s,t,f.rgb.rgb)*f.rgb.a*v_lit.x; else if(c==7) v=knot(v_q,R,s,t,f.rgb.rgb)*f.rgb.a; else if(c==8) v=ring(v_q,R,a,f.rgb.rgb)*f.rgb.a; else if(c==6) v=embers(v_q,R,f.ay.w,s,t)*f.rgb.a; else if(c==11) v=wisp(v_q,R,a,s,t,f.rgb.a);
  else if(c==12) v=vec4((toLin(v_c+.25)-toLin(vec3(.25)))*smoothstep(0.0,.16,v_q.x)*(1.0-smoothstep(.90,1.0,v_q.x))*s,0);      /* its sides are soft; along it one band goes on in the next. The console added the color to the picture as shown: as light over a mid wall that is this much */
  else if(c==19){ uint h=uint(f.rgb.w+.5); float q=v_q.y,w=smoothstep(0.0,.42,q)*(1.0-smoothstep(.58,1.0,q)); v=vec4((toLin(vec3(h>>16,h>>8&255u,h&255u)/255.0+.25)-toLin(vec3(.25)))*v_c.x*w*(.35+.65*vno(vec2(q*17.0+s,s)))*.45,0); }      /* what a swung limb leaves in the eye: soft at both its ends, drawn out in threads */
  if(c>12&&c!=19){ bool own; v=rite(c,f,z,sz,none,to,own); if(own) soft=1.0; }
  if(c==9||c==10){ float pz; v=piece(f.at.xyz,f.ax.xyz,f.ay.xyz,R,c,f.rgb.rgb,v_lit,s,v_w,pz); soft=sat((sz-pz)/.012+1.0); }
  if(c==2){ float st=0.0,l=max(lum(v_lit),1e-3); for(int i=0;i<u_nlights;i++) if(abs(lights[i].d.w-.88)<.001&&abs(lights[i].k.x-.985)<.001) st=smoothstep(.2,.4,f.rgb.r);      /* white steam in a kill move, whose lamp tells. Lit by torches alone it was a brown rag in front of her: it takes the pale light of that lamp, is thinner, and does not end at the edge of its card */
    v.rgb=mix(v.rgb,lum(v.rgb)/l*vec3(.88,.95,1.08)*(min(l*1.6,.55)+.45),st); v*=mix(1.0,.5*(1.0-smoothstep(.9,1.25,length(v_q)/R)),st); }
  v.rgb*=c==2||c==9||c==10||c==17?expose(texelFetch(u_expo,ivec2(0),0),u_look):c==0?1.25:1.7; o=min(v,vec4(90.0))*soft*smoothstep(.12,.45,z); if(any(isnan(o))||any(isinf(o))) o=vec4(0); })";
