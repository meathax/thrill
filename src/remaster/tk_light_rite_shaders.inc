/* GLSL for tk_light_rite.inc: a fighter earns the kill move. Colours of the fire in the floor are light as the room's
 * lamps give it (k_shade_fs), those of the cards as seen on the screen (k_fx_main). */

/* What every pass of it knows. u_rite: where, how far the cracks reach, how hot | u_him: where he stands now, the pillar, how high it is |
 * u_wave: how far the blow has run over the floor, how strong it is, seconds of the moment, how far the fire rules the room | u_hue: his own colour, light on his outline */
static const char k_rite[] = R"(
uniform vec4 u_rite,u_him,u_wave,u_hue;
/* Heat to light: dull red, orange, a yellow heart. */
vec3 coals(float h){ return vec3(1.0,.030,.004)*smoothstep(.0,.40,h)*1.05+vec3(1.0,.17,.018)*smoothstep(.40,1.10,h)*1.9+vec3(1.0,.50,.16)*smoothstep(1.02,1.7,h)*4.6; }
/* The pillar as a mirror sees it: a soft shaft of light. o + d*t, up to t = far */
vec3 shaft_of(vec3 o,vec3 d,float far){ if(u_him.z<=0.0) return vec3(0); vec2 h=u_him.xy-o.xz; float t=dot(h,d.xz)/max(dot(d.xz,d.xz),1e-5); if(t<=0.0||t>far+.8) return vec3(0); vec3 p=o+d*t; float r=length(p.xz-u_him.xy); return (vec3(1.0,.070,.020)*exp(-r*r*3.2)+mix(vec3(1.0,.30,.12),u_hue.rgb,.4)*exp(-r*r*16.0)*.8)*(1.0-smoothstep(u_him.w*.45,u_him.w,p.y))*u_him.z; }
)";
/* The floor breaks open. */
static const char k_rite_floor[] = R"(
vec2 r22(vec2 p){ vec3 a=fract(vec3(p.xyx)*vec3(.1031,.1030,.0973)); a+=dot(a,a.yzx+33.33); return fract((a.xx+a.yz)*a.zy); }
/* To the nearest seam between shards about 1 across; to: the way there. */
float seam(vec2 p,out vec2 to){ vec2 n=floor(p),f=p-n,g0=vec2(0),r0=vec2(0); float d=9.0; for(int j=-1;j<=1;j++) for(int i=-1;i<=1;i++){ vec2 g=vec2(i,j),r=g+r22(n+g)*.92+.04-f; float e=dot(r,r); if(e<d){ d=e; r0=r; g0=g; } }
  d=9.0; to=vec2(1,0); for(int j=-2;j<=2;j++) for(int i=-2;i<=2;i++){ vec2 g=g0+vec2(i,j),r=g+r22(n+g)*.92+.04-f,e=r-r0; if(dot(e,e)>1e-5){ e=normalize(e); float x=dot(.5*(r0+r),e); if(x<d){ d=x; to=e; } } } return d; }
/* c: the floor as it is lit so far | dif: its paint | relief: its bumps (n) and how deep its own joints lie (ao) | px: metres in a pixel */
vec3 broken(vec3 c,vec3 dif,vec3 n,vec3 V,vec3 P,float ao,float px,float wet){ vec2 at=P.xz-u_rite.xy; float r=length(at),t=u_wave.z,R=u_rite.z,h=u_rite.w; vec3 L=vec3(0);
  if(h>.002&&r<R*1.35+.3){ float rag=noise3(vec3(P.xz*1.35,2.0))*.62+noise3(vec3(P.xz*4.1,5.0))*.38, far_=(r+(rag-.5)*1.3*min(R,1.6))/R, grow=1.0-smoothstep(.42,1.0,far_);
    if(grow>.004){ vec2 q=P.xz+(vec2(noise3(vec3(P.xz*2.7,1.0)),noise3(vec3(P.xz*2.7,8.0)))-.5)*.26+(vec2(noise3(vec3(P.xz*9.0,3.0)),noise3(vec3(P.xz*9.0,6.0)))-.5)*.075+(vec2(noise3(vec3(P.xz*31.0,3.0)),noise3(vec3(P.xz*31.0,6.0)))-.5)*.018, a,b;
      /* great cracks, and fine ones that leave them and die out in the stone */
      float d1=seam(q*1.75+3.3,a)/1.75, d2=seam(q*5.2+11.7,b)/5.2, some=smoothstep(.46,.70,noise3(vec3(P.xz*1.9,12.0))+.20*grow)*(1.0-smoothstep(.45,.9,r/R)), w1=(.0045+.0165*noise3(vec3(P.xz*3.3,4.0)))*smoothstep(.0,.55,grow), w2=.0042*some*smoothstep(.25,.9,grow);
      float m1=1.0-smoothstep(w1-px*.6,w1+px*.9,d1), m2=(1.0-smoothstep(w2-px*.6,w2+px*.9,d2))*step(1e-4,w2), own=(1.0-smoothstep(.12,.34,ao))*grow*(1.0-smoothstep(.35,1.0,r/R))*smoothstep(.40,.68,noise3(vec3(P.xz*2.3,21.0)));      /* where the stones have joints of their own it burns in them too */
      /* it burns below the floor: at the lip of a crack one sees its cold wall first */
      float in1=1.0-smoothstep(.10,.95,d1/max(w1,1e-4)), in2=1.0-smoothstep(.0,1.0,d2/max(w2,1e-4)), flow=.62+.62*noise3(vec3(P.xz*3.7+vec2(t*.21,-t*.17),t*.55))+.20*noise3(vec3(P.xz*17.0,t*1.4));
      float T=h*flow*(.34+.72*grow)*mix(1.18,.55,smoothstep(.1,.95,r/R)); vec3 e=coals(T*(.42+.75*in1))*m1; e=max(e,coals(T*(.40+.45*in2))*m2*.85); e=max(e,coals(T*.50)*own*.8);
      float deep=max(m1,m2); c*=1.0-.92*deep; c*=1.0-.42*grow*exp(-d1*13.0)*min(1.0,h*1.4);      /* soot along the lips */
      /* its light on the stone beside it, and on what sticks out of the stone */
      float s1=exp(-d1/.050)*.80+exp(-d1/.016)*.9, s2=exp(-d2/.020)*.55*some, up_=.45+1.25*sat(dot(n.xz,a)+.18); vec3 glow_=vec3(1.0,.060,.012)*(s1*up_+s2)*T*T*2.1;
      L+=glow_*(dif*1.6+.012+.055*wet*pow(1.0-sat(dot(n,V)),3.0)); c+=e*1.35; } }
  if(u_wave.y>.002){ float x=r-u_wave.x, w=.10+.055*u_wave.x, g=exp(-x*x/(w*w)*(x>0.0?5.0:.55)), an=atan(at.y,at.x), s=.35+1.1*pow(noise3(vec3(cos(an)*9.0,sin(an)*9.0,r*1.1-t*2.0)),1.6); L+=(vec3(1.0,.10,.028)*2.2+mix(vec3(1.0,.45,.22),u_hue.rgb,.35)*3.4*exp(-x*x/(w*w)*26.0))*g*s*u_wave.y*(dif*1.7+.020+.10*wet); }      /* the blow runs out over the floor */
  return c+L; }
)";
/* Fire and lightning of the moment, on cards (k_fx_main calls them). */
static const char k_rite_fx[] = R"(
/* The pillar: sheets of streaming fire, one round the other, found where the ray goes through them. The sheets before him are thin, so he stays to be seen.
 * at: its foot, far: how far along d the room is, lit: that is he and not the room behind him */
/* It is wide at the foot, drawn in at his hips and torn open at the top; no sheet shows its side as a line. */
vec4 pillar(vec3 o,vec3 d,vec3 at,float R,float H,float far,bool him,float t,vec3 hue,float big){ vec2 h=o.xz-at.xz; float A=dot(d.xz,d.xz),B=dot(h,d.xz),l=length(d); vec3 L=vec3(0); float veil=0.0; if(A<1e-5) return vec4(0); vec2 dn=d.xz/sqrt(A);
  for(int j=0;j<5;j++){ float f=float(j), r=R*(1.0-.19*f), D=B*B-A*(dot(h,h)-r*r); if(D<=0.0) break; D=sqrt(D);
    for(int k=0;k<2;k++){ float s=(-B+(k==0?D:-D))/A; if(s<.05) continue; float soft=sat((far-s)*l/.16); if(soft<=0.0) continue; vec3 p=o+d*s-at; if(p.y<-.02||p.y>H) continue; float y=p.y/H;
      float a=.75*p.y+t*(2.1+.5*f)+f*1.9, ca=cos(a),sa=sin(a); vec2 q=mat2(ca,sa,-sa,ca)*p.xz; float v=p.y-t*(3.1+.75*f);
      vec3 g=vec3(q*(3.0+.7*f),v*.85+f*7.0); vec2 bend=vec2(noise3(g*1.3+3.0),noise3(g*1.3+vec3(9.0,4.0,1.0)))-.5; g.xy+=bend*(1.0+1.3*y); g.xy+=(vec2(noise3(g*3.7+7.0),noise3(g*3.7+vec3(2.0,8.0,5.0)))-.5)*.42;
      float n1=1.0-abs(2.0*noise3(g*vec3(1.6,1.6,1.0))-1.0), n2=1.0-abs(2.0*noise3(g*vec3(4.3,4.3,1.9)+5.0)-1.0), n3=noise3(g*vec3(.8,.8,.55)+2.0), m=smoothstep(.22,.72,n3);
      n1*=n1; n1*=n1; n2*=n2; n2*=n2; float fire=(n1*n1*1.25+n2*n2*.60*n1+.10*n1)*m+.030*m; float turn_=abs(dot(p.xz,dn))/r, wide=R*(.42+.62*exp(-p.y*2.6)+.52*y)*(.62+.85*n3), limb=mix(1.10,1.50,pow(1.0-turn_,2.0))*smoothstep(.08,.74,turn_)*(1.0-smoothstep(.72,1.08,r/wide));
      float top=1.0-smoothstep(.30,1.0,y+.38*(n3-.5)), foot=(1.0+.5*exp(-p.y*5.0))*smoothstep(-.02,.09+.16*n3,p.y), front=k==0?1.0:him?.05:.34; float e=fire*limb*top*foot*soft*front*(.55+.45*big);
      vec3 c=mix(vec3(1.0,.050,.012),vec3(1.0,.22,.050),smoothstep(.10,.75,e)); c=mix(c,hue*vec3(1.15,.8,.8)+vec3(.30,.0,.0),(j>2?.22:.06)*smoothstep(.12,.6,e)); L+=c*e*1.45+vec3(1.0,.42,.10)*smoothstep(.62,1.6,e)*1.5; } }
  return vec4(L*big,0); }
/* The room's own simulated fire, in blood red: it gives the pillar a body. */
vec4 hellfire(vec2 q,float w,float h,float s,float t,float k,vec3 hue){ vec4 v=fire(q,w,h,s,t,k); float e=max(v.r,0.0),x=1.0-exp(-e*.30),hot=smoothstep(.60,.97,x); v.rgb=x*(.22+.78*x)*mix(vec3(.74,.012,.004),mix(vec3(1.50,.36,.035),hue*vec3(1.5,.5,.3),.10),hot*hot); v.a=sat(v.a*1.15); return v; }      /* never brighter than it is red: more light would only make it pink */
/* Lightning in its own colour: a white thread, light close round it, branches that die out. */
vec4 arc(vec2 q,float len,float w,float s,vec3 col){ float px=1.0/max(g_dense,1.0),wide=w*2.4/len,big=.40+.85*pow(x21(vec2(s*1.7,4.0)),2.0); vec2 p=q/len; if(abs(p.x)>1.10) return vec4(0); float ends=(1.0-smoothstep(.97,1.08,abs(p.x))),d=thread(p,.047,wide,s,3.0,-1.0,1.0)*len,c=max(.0056*big*(.6+.6*vno(vec2(p.x*9.0,s))),px*.68); vec3 deep=mix(col*col,vec3(.15,.20,1.0),.18);
  float near_=(1.0-smoothstep(.022,.076,d/len)), edge=(1.0-smoothstep(.72,1.0,abs(q.y)/w)), sway=.5*(vno(vec2(p.x*2.86+s*3.7,21.93))-.5)+.27*(vno(vec2(p.x*6.09+s*3.7+9.1,22.93))-.5), off=abs(p.y-sway*wide*min(smoothstep(-1.0,-.65,p.x),(1.0-smoothstep(.65,1.0,p.x))))*len;      /* d is known close by only; the wide glow goes by the thread's great bends, or it shows steps */
  vec3 L=(exp(-d*d/(c*c))*mix(vec3(1.0),col,.09)*24.0+(mix(vec3(1.0),col,.80)*1.9*exp(-d/(c*1.5))+col*1.5*exp(-d/(c*4.5)))*near_+deep*.44*exp(-off/(w*.22))*edge)*ends*(.22+.85*big);
  for(int k=0;k<6;k++){ float z=s+float(k)*2.9+1.7,x0=-.85+1.5*x21(vec2(z,1.0)),run=.22+.68*pow(x21(vec2(1.0,z)),2.0),lean=(x21(vec2(z,2.0))-.5)*3.0; vec2 o=vec2(x0,way(x0*1.1,s,3.0)*wide*min(smoothstep(-1.0,-.65,x0),(1.0-smoothstep(.65,1.0,x0)))),e=normalize(vec2(1.0,lean)),r=p-o; r=vec2(dot(r,e),dot(r,vec2(-e.y,e.x))); if(r.x<-.02||r.x>run) continue; float g=(1.0-r.x/run)*edge,b=thread(vec2(r.x-1.0,r.y),.034,wide*.9,z,3.0,-1.0,2.0)*len,cb=max(.0026*g,px*.52); L+=g*(.3+.7*big)*(exp(-b*b/(cb*cb))*mix(vec3(1.0),col,.38)*8.5+col*1.2*exp(-b/(cb*4.5))); }
  return vec4(L,0); }
/* A grain that glows, drawn out along its way. half_: half that way */
vec4 grain(vec2 q,float R,float half_,float h){ float px=1.0/max(g_dense,1.0),u=sat((q.x+half_)/max(2.0*half_,1e-5)),w=R*(.22+.78*u*u),r=max(w,px*.55),k=min(1.0,w/r*1.1+.12),d=length(vec2(max(abs(q.x)-half_,0.0),q.y)); return vec4(heat(h*(.45+.55*u))*(exp(-d*d/(r*r))+.050*exp(-d/(r*2.0)))*k*(.08+.92*u*u),0); }
)";
