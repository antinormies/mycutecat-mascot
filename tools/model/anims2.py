from anims import *
import anims
up=lambda s,H=(0,1,.1),N=(-1,0,0):(H,N)
def typing(t,T):  # torso stays still on purpose
    w=2*pi*4/T
    a=both(lambda s:arm_ik(s,(.095+.012*S(w*t/4+s),1.015+.028*max(0,S(w*t+(0 if s>0 else pi))),.235),(1,-.7,-.3),(-.25,-.12,1),(-.05,-1,-.1)))
    return dict(hips=(0,-.012,-.01),rot=dict(Hips=(3,0,0),Spine=(5,0,0),Chest=(4,0,0),Neck=(5,0,0),Head=(6,0,0)),arms=a,tail=tail(t,2*pi/T,10),ears=both(lambda s:(0,0,-4)),braid=(3,0)),face(eyeLookDown_B=.55,mouthSmile_B=.35,browInnerUp=.1)
def listen(t,T):
    w=2*pi/T;b=S(w*t)
    a={1:arm_ik(1,(.205,1.40,.075),(1,-.7,-.1),(.05,1,.12),(-.75,0,.65)),-1:arm_ik(-1,(.06,1.02,.17),(1,-.5,-.2),(-.9,-.1,.4),(0,-.4,-.9))}
    return dict(hips=(.02,-.012,0),rot=dict(Hips=(0,6,3),Spine=(3,3,-3),Chest=(3,4,-4),Neck=(1,0,-3),Head=(2+1.5*S(2*w*t),-8,-12+1.5*b)),arms=a,feet={1:(0,0,0,8,0),-1:(0,0,0,4,0)},tail=tail(t,w*2,8,base=4),ears={1:(6,0,8+4*S(4*w*t)),-1:(0,0,-4)},braid=(0,2*b)),face(eyeLookUp_B=.25,eyeLookOut_L=.45,eyeLookIn_R=.45,browInnerUp=.55,browOuterUp_B=.35,mouthSmile_B=.35,eyeBlink_B=blink(t,[1.7]))
def think(t,T):
    w=2*pi/T;b=S(w*t);tp=max(0,S(4*w*t))
    a={1:arm_ik(1,(.045,1.235,.175),(.6,-1,.25),(-.35,.92,-.05),(-.2,-.1,-1)),-1:arm_ik(-1,(-.02,1.04,.165),(1,-.5,0),(-.95,.15,.1),(0,-.3,-1))}
    return dict(hips=(-.02,-.012,0),rot=dict(Hips=(0,3,-3),Spine=(1,0,2),Chest=(1,0,2),Head=(-5+b,-11,7+2*b)),arms=a,feet={1:(.02,0,.02,14,-10*tp),-1:(0,0,0,6,0)},tail=tail(t,w,11,base=3),ears=both(lambda s:(0,0,-5-5*blink(t,[2.6],.4))),braid=(0,2*b)),face(eyeLookUp_B=.75,eyeLookIn_L=.55,eyeLookOut_R=.55,browInnerUp=.3,browOuterUp_L=.6,mouthPucker=.35,mouthLeft=.3,eyeBlink_B=blink(t,[1.2,3.1]))
def talk(t,T):
    w=2*pi/T
    def arm(s):
        k=.5+.5*S(2*w*t+(0 if s>0 else 2.2));o=arm_ik(s,(.17+.05*k,1.06+.07*k,.20+.03*k),(1,-.8,-.2),(.35,.25+.35*k,.85),(-.25,.8,.35));return mix(arm_ik(s,(.12,1.02,.17),(1,-.8,-.2),(-.3,.0,.9),(-.6,-.6,.1)),o,k)
    b=S(w*t);return dict(hips=(.012*b,-.012,0),rot=dict(Hips=(0,3*b,1.5*b),Spine=(2,0,-1.5*b),Chest=(2+S(2*w*t),4*S(w*t+.4),-b),Head=(2.5*S(3*w*t),5*S(w*t+.8),4*S(2*w*t))),arms=both(arm),feet=both(lambda s:(0,0,0,6,0)),tail=tail(t,2*w,12),ears=both(lambda s:(0,0,-4+3*S(2*w*t))),braid=(2*b,2*S(w*t-.6)),skirt=(0,1.5*S(w*t-.5))),face(mouthSmile_B=.4,browInnerUp=.25+.2*S(2*w*t),eyeBlink_B=blink(t,[.9,2.9]))
def idea(t,T):
    f=K(t,[(.15,0),(.5,1),(T-.5,1),(T,0)]);h=blink(t,[.55],.4)
    a=arm_ik(1,(.20,1.45,.13),(1,-.8,0),(-.05,1,.05),(-.3,0,1));o=arm_ik(-1,(.17,.965,.06),(1,.1,-.6),(-.6,-.5,.4),(-.5,-.2,-.6))
    return dict(hips=(0,-.012+.03*h,0),rot=dict(Hips=(0,0,-2*f),Spine=(-2*f,0,2*f),Chest=(-3*f,3*f,1*f),Head=(-4*f,3*f,-7*f)),arms={1:mix(relaxed(1),a,f),-1:mix(relaxed(-1),o,f)},feet=both(lambda s:(0,.028*h,0,6,8*h)),tail=tail(t,2*pi*2/T,12,base=4*f),ears=both(lambda s:(0,0,8*f)),braid=(4*h,0)),face(mouthSmile_B=.5+.4*f,jawOpen=.35*f,browInnerUp=.8*f,browOuterUp_B=.7*f,eyeWide_B=.45*f,eyeBlink_B=blink(t,[.1,1.7]))
def clap(t,T):
    w=2*pi*2/T;c=.5+.5*C_(w*t);b=S(2*pi*t/T)
    a=both(lambda s:arm_ik(s,(.030+.085*c,1.17+.02*c,.205),(1,-.8,-.2),(-.12,.75,.65),(-1,.05,-.05)))
    return dict(hips=(0,-.014-.010*(1-c),0),rot=dict(Hips=(0,0,1.5*b),Spine=(2,0,-1.5*b),Chest=(2,0,-b),Head=(-2+2*c,0,5*b)),arms=a,feet=both(lambda s:(0,0,0,6,0)),tail=tail(t,2*pi/T,14),ears=both(lambda s:(0,0,-6*(1-c))),braid=(3*(1-c),2*b)),face(mouthSmile_B=.9,jawOpen=.55,eyeBlink_B=1,browInnerUp=.4)
def laugh(t,T):
    w=2*pi*5/T;j=S(w*t);b=S(2*pi*t/T)
    a={1:arm_ik(1,(.035,1.285,.185),(1,-.9,-.1),(-.8,.45,-.1),(-.1,-.15,-1)),-1:arm_ik(-1,(.03,1.0,.165),(1,-.4,-.2),(-.95,-.05,.15),(0,-.2,-1))}
    return dict(hips=(0,-.016+.004*j,0),rot=dict(Spine=(7+1.5*j,0,b),Chest=(6+1.5*j,0,b),Neck=(2,0,0),Head=(4-2*j,3*b,6+3*b)),arms=a,shrug=5+3*j,feet=both(lambda s:(0,0,0,4,0)),tail=tail(t,2*pi*2/T,16),ears=both(lambda s:(0,0,-14+4*j)),braid=(4*j,2*b)),face(mouthSmile_B=1,jawOpen=.6+.2*j,eyeBlink_B=1,cheekSquint_B=.8,browInnerUp=.6)
def surprised(t,T):
    f=K(t,[(0,0),(.34,1),(T-.5,1),(T,0)]);h=blink(t,[.16],.32)
    hi=lambda s:arm_ik(s,(.125,1.235,.165),(1,-.7,0),(-.25,.95,.05),(-.6,-.1,-.8));md=lambda s:arm_ik(s,(.17,1.08,.19),(1,-.7,0),(-.1,.45,.85),(-.95,-.2,.1))
    a=both(lambda s:mix(relaxed(s),md(s),2*f) if f<.5 else mix(md(s),hi(s),2*f-1))
    return dict(hips=(0,-.012+.05*h,-.03*f),rot=dict(Spine=(-4*f,0,0),Chest=(-5*f,0,0),Head=(-3*f,0,3*f)),arms=a,shrug=7*f,feet=both(lambda s:(0,.047*h,-.03*f*0,4,12*h)),tail=[(0,0,0)]+[(-10*f,0,2*S(9*t+k)) for k in range(5)],ears=both(lambda s:(0,0,12*f)),braid=(8*h,0),flare=5*h),face(eyeWide_B=f,browInnerUp=f,browOuterUp_B=f,jawOpen=.55*f,mouthFunnel=.45*f)
def heart(t,T):
    w=2*pi/T;b=S(w*t);p2=.5+.5*S(2*w*t)
    a=both(lambda s:arm_ik(s,(.050,1.135,.205+.02*p2),(1,-.55,-.2),(-.42,.88,.1),(-.35,-.25,.9)))
    return dict(hips=(.02*b,-.014,0),rot=dict(Hips=(0,0,3*b),Spine=(1,0,-3*b),Chest=(1,0,-2*b),Head=(0,0,8*b)),arms=a,feet=both(lambda s:(0,0,0,5,0)),tail=tail(t,w*2,13,base=3),ears=both(lambda s:(0,0,-7)),braid=(0,-4*S(w*t-.6)),skirt=(0,-2*S(w*t-.6))),face(mouthSmile_B=.95,jawOpen=.25,eyeBlink_B=K(t,[(1.0,0),(1.15,1),(2.1,1),(2.25,0)]),cheekSquint_B=.4,browInnerUp=.5)
def shrug(t,T):
    f=K(t,[(.1,0),(.55,1),(T-.65,1),(T,0)])
    a=both(lambda s:mix(relaxed(s),arm_dir(s,(.42,-.90,.05),(.72,.18,.62),(.88,.08,.42),(-.05,1,.1)),f))
    return dict(hips=(0,-.012,0),rot=dict(Spine=(-2*f,0,0),Chest=(-1*f,0,0),Head=(1*f,4*f,11*f)),arms=a,shrug=12*f,feet=both(lambda s:(0,0,0,6,0)),tail=tail(t,2*pi/T,9),ears=both(lambda s:(0,0,-16*f)),braid=(0,2*f)),face(browInnerUp=.8*f,browOuterUp_B=.6*f,mouthFrown_B=.45*f,mouthPucker=.2*f,eyeLookUp_B=.35*f,eyeBlink_B=blink(t,[.35,1.6]))
def facepalm(t,T):
    f=K(t,[(.1,0),(.7,1),(T-.7,1),(T,0)]);sh=S(2*pi*2*t)*K(t,[(.8,0),(1.1,1),(T-1.0,1),(T-.7,0)])
    a={1:mix(relaxed(1),arm_ik(1,(.030,1.385,.185),(1,-.7,.1),(-.75,.65,-.1),(-.1,0,-1)),f),-1:mix(relaxed(-1),arm_ik(-1,(-.02,1.03,.165),(1,-.5,0),(-.95,.15,.1),(0,-.3,-1)),f)}
    return dict(hips=(0,-.014,0),rot=dict(Spine=(4*f,0,0),Chest=(5*f,0,0),Neck=(5*f,0,0),Head=(9*f,4*sh,3*f)),arms=a,feet=both(lambda s:(0,0,0,5,0)),tail=tail(t,2*pi/T,6),ears=both(lambda s:(0,0,-26*f)),braid=(3*f,2*sh)),face(eyeBlink_B=f,browDown_B=.5*f,mouthFrown_B=.45*f,browInnerUp=.2*f)
def sway(t,T):
    w=2*pi/T;b=S(w*t);a=both(lambda s:arm_ik(s,(.030,1.0,.175),(1,-.4,-.2),(-.75,-.45,.3),(0,-.3,-.9)))
    return dict(hips=(.035*b,-.014-.006*abs(C_(w*t)),0),rot=dict(Hips=(0,3*b,4*b),Spine=(1,0,-4*b),Chest=(1,-2*b,-3*b),Neck=(0,0,2*b),Head=(1,0,8*S(w*t-.25))),arms=a,feet=both(lambda s:(.01,0,0,8,0)),tail=tail(t,w,15),ears=both(lambda s:(0,0,-7+3*b)),braid=(0,-6*S(w*t-.6)),skirt=(0,-4*S(w*t-.6))),face(mouthSmile_B=.75,eyeBlink_B=K(t,[(0,1),(T*.62,1),(T*.66,0),(T*.92,0),(T*.96,1),(T,1)]),browInnerUp=.45)
def headbang(t,T):
    w=2*pi*4/T;d=.5+.5*C_(w*t);b=S(w*t/4)
    a={1:arm_ik(1,(.185,1.33+.04*d,.13),(1,-.8,0),(-.05,1,.15),(-.4,0,1)),-1:arm_ik(-1,(.12,1.08-.03*d,.18),(1,-.8,-.1),(-.35,.2,.9),(-.7,-.6,.1))}
    return dict(hips=(.02*b,-.018-.020*d,0),rot=dict(Hips=(2*d,3*b,2*b),Spine=(3+4*d,0,-2*b),Chest=(2+4*d,0,-b),Neck=(6*d-1,0,0),Head=(13*d-5,0,3*b)),arms=a,feet=both(lambda s:(.02,0,0,10,0)),tail=tail(t,w/2,17),ears=both(lambda s:(0,0,-10*d)),braid=(-9*d+3,-3*b),flare=2*d),face(mouthSmile_B=.8,jawOpen=.35+.3*d,browDown_B=.35,eyeSquint_B=.4,eyeBlink_B=K(t%T,[(0,1),(T*.45,1),(T*.5,0),(T*.93,0),(T,1)]))
def sing(t,T):
    w=2*pi/T;b=S(w*t);k=.5+.5*S(w*t-.6)
    o=mix(arm_ik(-1,(.17,1.03,.17),(1,-.8,-.2),(.5,.1,.8),(-.2,.7,.5)),arm_dir(-1,(.86,-.02,.30),(.72,.52,.34),(.75,.6,.2),(-.2,.5,.8)),k)
    return dict(hips=(.022*b,-.014,0),rot=dict(Hips=(0,4*b,3*b),Spine=(-1,0,-3*b),Chest=(-2,-3*b,-2*b),Head=(-3-3*k,-5*b,6*b)),arms={1:arm_ik(1,(.030,1.185,.215),(1,-.9,-.1),(-.55,.78,-.1),(-.5,-.3,-.8)),-1:o},feet=both(lambda s:(.01,0,0,8,0)),tail=tail(t,w*2,14),ears=both(lambda s:(0,0,-8+3*b)),braid=(0,-5*S(w*t-.6)),skirt=(0,-3*S(w*t-.6))),face(mouthSmile_B=.4,browInnerUp=.7,eyeBlink_B=K(t,[(0,0),(.9,0),(1.05,1),(2.7,1),(2.85,0),(T,0)]))
def petted(t,T):
    w=2*pi/T;b=S(w*t);a=both(lambda s:paw(s,.075,1.12,.18,(-.45,.45,.75),(-.35,-.8,.2)))
    return dict(hips=(.012*b,-.022,0),rot=dict(Hips=(0,0,2*b),Spine=(2,0,-2*b),Chest=(1,0,-2*b),Neck=(-2,0,0),Head=(-5+2*S(2*w*t),5*b,10*b)),arms=a,shrug=6,feet=both(lambda s:(-.01,0,0,-4,0)),tail=tail(t,2*w,16,base=2),ears=both(lambda s:(0,0,-24+4*S(2*w*t))),braid=(0,-3*b)),face(eyeBlink_B=1,mouthSmile_B=1,cheekSquint_B=.6,browInnerUp=.7,jawOpen=.10)
def held(t,T):
    w=2*pi/T;b=S(w*t);k=S(2*w*t)
    lg=lambda s:((.06,-.97,.20+.16*k*s),(.02,-.90,-.30+.12*k*s),24)
    a=both(lambda s:arm_dir(s,(.80,.30+.10*s*k,.15),(.55,.75,.30+.1*k),(.4,.85,.3),(-.3,0,1)))
    return dict(hips=(.01*b,.13,0),rot=dict(Hips=(4,3*b,5*b),Spine=(2,0,-2*b),Chest=(0,0,-2*b),Head=(3,-4*b,5*b)),arms=a,shrug=6,legs=both(lg),tail=tail(t,w,15,x=-4),ears=both(lambda s:(0,0,-15+5*k)),braid=(4*k,5*b),skirt=(3*k,4*b)),face(eyeWide_B=.8,browInnerUp=1,jawOpen=.35,mouthFunnel=.3,mouthFrown_B=.15)
def sad(t,T):
    w=2*pi/T;b=S(w*t);j=S(5*w*t)
    a={1:arm_ik(1,(.075,1.33,.175),(1,-.7,0),(-.5,.75,-.1),(-.3,0,-1)),-1:arm_ik(-1,(-.01,1.0,.175),(1,-.4,-.2),(-.9,-.2,.2),(0,-.3,-.9))};a[1]=a[1]+np.array([[0,0,0],[.03*j,0,0],[0,0,0],[0,0,0]])
    return dict(hips=(0,-.018,0),rot=dict(Spine=(6+.8*j,0,0),Chest=(6+.8*j,0,0),Neck=(5,0,0),Head=(8,3*b,5)),arms=a,shrug=4+j,feet=both(lambda s:(-.02,0,0,-8,0)),tail=[(0,0,0)]+[(-3,0,3*S(w*t-k*.5)) for k in range(5)],ears=both(lambda s:(0,0,-36+2*b)),braid=(2,0)),face(browInnerUp=1,mouthFrown_B=.9,eyeSquint_B=.4,eyeBlink_L=1,eyeBlink_R=.45,mouthPucker=.15,mouthShrugLower=.5)
def hiphop(t,T):
    # beats 0-3: rock steps with swinging arms, 4-7: raise the roof; the drop lands on every beat
    b=t/(T/8);dn=(.5+.5*C_(2*pi*b))**1.4;x=S(pi*b/2+pi/4);r=K(b,[(3.3,0),(4,1),(7.3,1),(8,0)]) if b>=.7 else K(b,[(0,.0),(.7,0)])
    sw=S(pi*b+pi/2);pop=S(2*pi*b/2+pi/2)
    def low(s):
        k=.5+.5*s*sw;return mix(arm_dir(s,(.72,-.62,-.30),(.62,-.45,.62),(.55,-.35,.75),(-.3,-.9,-.2)),arm_ik(s,(.0,1.10,.215),(1,-.35,0),(-.85,.15,.35),(0,-.5,-.85)),k)
    def roof(s):return arm_dir(s,(.80,.10+.38*(1-dn),.22),(.18,.97,.12),(.10,.97,.20),(-.85,-.30,.05))
    st=lambda s:max(0,S(pi*b+(0 if s>0 else pi)))**2
    return dict(ground=0,hips=(.050*x,-.020-.055*dn,-.01),rot=dict(Hips=(5+3*dn,9*x,-3*x),Spine=(5+3*dn,-5*x,3*x),Chest=(3+4*dn-5*r,-7*x*(1-r),5*pop*(1-r)),Neck=(2*dn,0,0),Head=(-7+11*dn,-5*x,5*pop)),arms={s:mix(low(s),roof(s),r) for s in(1,-1)},shrug=5*(1-dn)*r,feet=both(lambda s:(.050+.03*st(s),.040*st(s),.02*s*x,16,8*st(s))),tail=tail(t,2*pi/(T/4),19,base=0),ears=both(lambda s:(0,0,-11*dn)),braid=(8*dn-3,-7*S(pi*b/2-.2)),skirt=(2*dn,-4*x),flare=3*dn),face(mouthSmile_L=.95,mouthSmile_R=.55,jawOpen=.12+.35*r*(1-dn),browDown_R=.45,browOuterUp_L=.7,eyeSquint_B=.35,eyeBlink_B=blink(t,[1.6,3.4]))
def idol(t,T):
    # 0-1 point to one side, 2-3 to the other, 4-5 paws on the cheeks, 6-7 open wide with a hop and a wink
    b=t/(T/8);bo=.5+.5*C_(2*pi*b)
    q=lambda a,e,d=.62:K(b,[(a-d,0),(a,1),(e-d,1),(e,0)]) if a>0 else max(K(b,[(e-d,1),(e,0)]),K(b,[(8-d,0),(8,1)]))
    L,R,C,O=q(0,2),q(2,4),q(4,6),q(6,8);tot=L+R+C+O;L,R,C,O=[v/tot for v in(L,R,C,O)]
    pt=lambda s:arm_dir(s,(.70,.70,.18),(.55,.82,.12),(.5,.85,.1),(-.75,.45,-.35));hip=lambda s:arm_ik(s,(.165,.965,.05),(1,.1,-.5),(-.6,-.5,.4),(-.5,-.2,-.6))
    ck=lambda s:arm_ik(s,(.150,1.265,.135),(1,-.9,-.1),(-.12,.98,-.05),(-.8,0,-.55));fr=lambda s:arm_ik(s,(.17,1.17,.24),(1,-.7,-.1),(.05,.55,.8),(-.75,.3,-.4));op=lambda s:arm_dir(s,(.93,.18,.25),(.80,.52,.28),(.75,.6,.25),(-.55,.75,-.25))
    def arm(s):
        a,o=(L,R) if s>0 else (R,L);m=3.2*(a*o+a*O+o*C+o*O);v=a*pt(s)+o*hip(s)+C*ck(s)+O*op(s)+m*fr(s);return np.array([n_(u) for u in v])
    sd=L-R;h=K(b,[(5.9,0),(6.35,1),(6.95,0)]) if 5.9<b<6.95 else 0;h=4*h*(1-h) if 0 else h
    up=.075*h;tb=S(2*pi*b/2)*C
    return dict(ground=up,hips=(-.045*sd+.02*tb,-.018-.024*bo*(1-h),0),rot=dict(Hips=(0,-8*sd,7*sd+3*tb),Spine=(1,3*sd,-6*sd-3*tb),Chest=(1-4*O,5*sd,-5*sd),Neck=(0,0,2*sd),Head=(1-4*O+2*bo,8*sd,6*sd+9*tb-5*O)),arms=both(arm),shrug=4*C,feet=both(lambda s:(.005+.02*O,.035*max(0,-s*sd)*(.3+.7*(1-bo)),.03*max(0,-s*sd),8,16*max(0,-s*sd)+18*h)),tail=tail(t,2*pi/(T/2),17,base=3*O),ears=both(lambda s:(0,0,-6*bo+5*O)),braid=(4*bo,-8*S(pi*b/2-.7)),skirt=(0,-5*sd),flare=3*bo+4*h),face(mouthSmile_B=1,jawOpen=.25+.45*O+.15*bo*(1-C),mouthPucker=.35*C,cheekSquint_B=.5*C,eyeBlink_B=blink(t,[.95]),**{'eyeBlink_R':K(b,[(6.2,0),(6.5,1),(7.3,1),(7.6,0)]) if b>3 else blink(t,[.95])},browInnerUp=.5,browOuterUp_B=.4*O)
def ballet(t,T):
    # 16 beats: rise with rounded arms, open, pirouette (8-12), curtsy (12.5-15)
    b=t/(T/16);pr=K(b,[(7,0),(8,1),(11.2,1),(12.2,0)]);cu=K(b,[(12.2,0),(13.4,1),(14.4,1),(15.7,0)]);up=K(b,[(.2,0),(2.5,1),(4,1),(6,0)]);sd=K(b,[(3.4,0),(5,1),(6.4,1),(7.4,0)]);tu=360*K(b,[(7.7,0),(12.1,1)])*(b>7.7)
    w=S(2*pi*b/8);low=lambda s:arm_ik(s,(.075,.945,.20),(1,-.05,0),(-.8,-.35,.25),(0,.2,-1));fif=lambda s:arm_dir(s,(.62,.80,.12),(-.22,.97,.12),(-.55,.80,.10),(-.2,-.95,.1));sec=lambda s:arm_dir(s,(.95,-.02,.25),(.92,.10,.34),(.92,-.05,.3),(0,-.35,.93));fst=lambda s:arm_ik(s,(.055,1.12,.235),(1,-.2,0),(-.95,.0,.2),(0,-.1,-1));sk=lambda s:arm_dir(s,(.74,-.66,.0),(.70,-.66,.18),(.75,-.60,.1),(-.55,-.75,-.1))
    arm=lambda s:mix(mix(mix(mix(low(s),fif(s),up),sec(s),sd),fst(s),pr),sk(s),cu)
    rl=max(up*.8,pr);ft={1:(-.02-.035*pr,.27*pr+.012*sd,.055*pr+.07*up*(1-pr)*0-.10*cu,14,34*pr+20*cu+14*rl*(1-pr)),-1:(-.02-.045*pr,0,0,14,20*rl)}
    return dict(ground=0,turn=tu,hips=(-.030*pr+.02*w*(1-pr)*(1-cu),-.012+.022*rl-.070*cu,0),rot=dict(Hips=(6*cu,0,2*w*(1-pr)),Spine=(-2*up+7*cu,0,-5*sd+0*w),Chest=(-3*up+7*cu,0,-5*sd),Neck=(0,0,2*w*(1-pr)),Head=(-6*up+8*cu,8*sd,7*sd-5*cu)),arms=both(arm),feet=ft,tail=tail(t,2*pi/(T/2),11,base=2*up),ears=both(lambda s:(0,0,-6-6*cu)),braid=(5*pr,-7*pr-4*S(2*pi*b/8-.6)*(1-pr)),skirt=(0,-3*w*(1-pr)),flare=9*pr*S(pi*np.clip((b-7.5)/4.6,0,1))),face(mouthSmile_B=.65,browInnerUp=.6,eyeBlink_B=max(K(b,[(1.2,0),(2,1),(3.6,1),(4.2,0)]),K(b,[(12.8,0),(13.4,1),(14.4,1),(14.9,0)]),blink(t,[3.1])),jawOpen=.12*pr)
A.update(Hip_Hop=(hiphop,4),Idol_Pop=(idol,4),Ballet_Twirl=(ballet,8),Typing=(typing,2),Listen=(listen,4),Think=(think,4),Talk=(talk,4),Idea=(idea,2.4),Clap=(clap,1),Laugh=(laugh,2),Surprised=(surprised,1.6),Heart=(heart,3),Shrug=(shrug,2.2),Facepalm=(facepalm,2.8),Sway=(sway,4),Headbang=(headbang,2),Sing=(sing,4),Petted=(petted,3),Held=(held,2),Sad=(sad,4))
NEW=list(A)[13:]
if __name__=='__main__':
    import sys;from multiprocessing import Pool
    with Pool(4) as po:res=po.map(bake,A)
    write(sys.argv[1],{r[0]:r[1] for r in res})
    for nm,(T,Q,H,F),O,W in res:
        if nm not in NEW:continue
        lo=min((skin(p_,O[i],W[i])[:,1].min(),p_) for i in range(0,len(Q),max(1,len(Q)//10)) for p_ in('Shoe_L','Shoe_R'))
        g=lambda a,b:np.degrees(np.arccos(np.clip((np.einsum('...ji,...ji->...',a,b)-1)/2,-1,1)));an=g(Q[:-1],Q[1:]);k=np.unravel_index(an.argmax(),an.shape);print(f"{nm:10} low {lo[0]*100:5.1f}cm  max turn {an.max():5.1f} {BN[k[1]]} @{k[0]/30:.2f}s  loop {g(Q[0],Q[-1]).max():.1f}")
