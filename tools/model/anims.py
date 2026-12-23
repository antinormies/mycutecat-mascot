from writeglb import *
from functools import partial
S=np.sin;C_=np.cos;pi=np.pi;both=lambda f:{s:f(s) for s in(1,-1)};
def mix(a,b,f):
    o=[]
    for u,v in zip(a,b):
        u,v=n_(u),n_(v);an=np.arccos(np.clip(u@v,-1,1));o.append(u if an<1e-5 else n_(S((1-f)*an)*u+S(f*an)*v))
    return np.array(o)
def blink(t,at,d=.2):return max([max(0,1-abs(t-a)/(d/2))**.6 if abs(t-a)<d/2 else 0 for a in at]+[0])
def tail(t,w,amp=9,base=0,x=0,lift=0,tw=.55):return [(x*(k>0)+(lift if k==0 else 0),0*k,(base if k else 0)+amp*(.4+.2*k)*S(w*t-k*tw)) for k in range(6)]
def face(**k):
    o={}
    for a,v in k.items():
        if a.endswith('_B'):o[a[:-2]+'_L']=o[a[:-2]+'_R']=float(np.clip(v,0,1))
        else:o[a]=float(np.clip(v,0,1))
    return o
PAWH=((0,-.6,.8),(0,-.8,-.6))
paw=lambda s,x=.12,y=1.25,z=.17,H=PAWH[0],N=PAWH[1]:arm_ik(s,(x,y,z),(1,-1,-.2),H,N)
def idle(t,T):
    w=2*pi/T;b=S(2*w*t)
    return dict(hips=(.008*S(w*t),-.006+.003*b,0),rot=dict(Hips=(0,0,1.2*S(w*t)),Spine=(1.2*b,0,-1*S(w*t)),Chest=(1.5*b,0,-.8*S(w*t)),Head=(-1.5*b,4*S(w*t),3*S(w*t+.6))),arms=both(lambda s:relaxed(s,.03*b)),tail=tail(t,w*2,8),ears=both(lambda s:(0,0,-14*blink(t,[T*.6 if s>0 else T*.63],.3))),braid=(2*b,2*S(w*t-.6)),skirt=(0,1.5*S(w*t-.5))),face(eyeBlink_B=blink(t,[1.1,3.2]),mouthSmile_B=.5)
def dance(t,T):
    w=2*pi/(T/4);sw=S(w*t);bo=abs(S(w*t));bo2=-.055*(1-abs(C_(w*t)));ph=sm(np.clip((S(w*t/2)+.35)/.7,0,1)) if 0 else .5+.5*S(w*t)
    a=both(lambda s:mix(paw(s,.125,1.20,.17),paw(s,.15,1.38,.13,(0,.35,.9),(0,-.9,.35)),.5+.5*s*sw))
    return dict(hips=(.045*sw,-.012+bo2*.8,0),rot=dict(Hips=(0,8*sw,7*sw),Spine=(3,-6*sw,-7*sw),Chest=(0,-6*sw,-5*sw),Neck=(0,0,4*sw),Head=(2,4*sw,11*sw)),arms=a,feet=both(lambda s:(.015,max(0,-s*sw)**2*.045,0,8,max(0,-s*sw)*14)),tail=tail(t,w,16),ears=both(lambda s:(0,0,-9*abs(sw))),braid=(3*bo,-9*S(w*t-.7)),skirt=(0,-6*S(w*t-.8)),flare=3*bo),face(mouthSmile_B=.9,jawOpen=.25+.3*bo,eyeBlink_B=K(t%T,[(0,0),(T*.5-.1,0),(T*.5,1),(T*.75-.1,1),(T*.75,0)]),browInnerUp=.4)
def groove(t,T):
    # side steps with rolling paws, clap on every 4th beat
    w=2*pi/(T/2);x=S(w*t);b=2*pi/(T/8);bo=abs(S(b*t/2));r=b*t
    a=both(lambda s:paw(s,.075+.02*S(r+s),1.15+.05*S(r+(pi if s<0 else 0)),.19+.045*C_(r+(pi if s<0 else 0)),(-.8,.1,.6),(-.1,-.9,.2)));u=both(lambda s:arm_dir(s,(.75,.55,.15),(.35,1,.15),(.3,1,.1),(0,0,1)))
    f=K(t,[(0,0),(T*.36,0),(T*.42,1),(T*.5,1),(T*.56,0),(T*.86,0),(T*.92,1),(T*.98,1),(T,0)]) if 0 else K(t,[(T*.30,0),(T*.41,1),(T*.5,1),(T*.61,0),(T*.74,0),(T*.85,1),(T*.89,1),(T,0)])
    ft=both(lambda s:(.02+s*.06*x,.05*max(0,S(b*t/2+(0 if s>0 else pi)))**2,0,10,0))
    return dict(hips=(.06*x,-.022-.028*(1-bo),0),rot=dict(Hips=(0,10*x,-4*x),Spine=(4*(1-f),0,3*x),Chest=(2-6*f,-8*x,3*x),Head=(-2-5*f,-6*x,8*S(b*t/2)*(1-f*.5))),arms={s:mix(a[s],u[s],f) for s in(1,-1)},feet=ft,tail=tail(t,b/2,18),ears=both(lambda s:(0,0,-8*bo)),braid=(5*bo,-8*S(w*t-.6)),skirt=(0,-5*S(w*t-.6)),flare=4*bo),face(mouthSmile_B=.8,jawOpen=.15+.75*f,eyeBlink_L=f,browInnerUp=.5*f)
SLP=.032
def sleep(t,T):
    # curled up on her left side, one hand under the cheek
    w=2*pi/T;b=S(w*t);br=.5+.5*b
    a={1:arm_ik(1,(.135,1.255,.14),(.2,-1,.6),(-.05,.95,-.05),(-1,0,-.1)),-1:arm_ik(-1,(-.015,1.10,.185),(1,-.7,.2),(-.85,.35,-.1),(0,-.2,-1))}
    return dict(hips=(-.06,-.730+SLP,-.02),rot=dict(Hips=(0,0,-90),Spine=(9+1.5*br,0,1),Chest=(9+2.2*br,0,3),Neck=(5,0,3),Head=(7-1.5*br,0,4)),arms=a,legs={-1:((-.02,-.70,.66),(-.03,-.74,-.60),16),1:((-.02,-.80,.55),(.0,-.62,-.72),16)},tail=[(0,0,0)]+[(-5-2*S(w*t-k*.5),0,-6+7*S(w*t-k*.6)) for k in range(1,6)],ears={-1:(0,0,-12-16*blink(t,[T*.55,T*.6],.3)),1:(0,0,42)},braid=(0,0),hang=0,bz={1:-42}),face(eyeBlink_B=1,mouthSmile_B=.35,jawOpen=.05+.1*br,browInnerUp=.3)
def bored(t,T):
    w=2*pi/T;sg=K(t,[(3.2,0),(4.0,1),(4.4,1),(5.2,0)]);out=K(t,[(4.3,0),(4.8,1),(5.4,1),(6.2,0)]);lk=K(t,[(0,0),(.7,1),(2.2,1),(2.9,0),(5.8,0),(6.4,-1),(7.3,-1),(8,0)]);tap=max(0,S(2*pi*2.5*t))*K(t,[(0,0),(.3,1),(2.7,1),(3.1,0),(6,0),(6.3,1),(7.6,1),(8,0)])
    a={1:arm_ik(1,(.055,1.215,.165),(.6,-1,.25),(.35,.9,-.1),(.75,-.3,-.5)),-1:arm_ik(-1,(-.02,1.03,.165),(1,-.5,0),(-.95,.15,.1),(0,-.3,-1))}
    return dict(hips=(-.03,-.014,0),rot=dict(Hips=(0,4,-5),Spine=(5-4*sg+4*out,0,4),Chest=(5-6*sg+6*out,0,3),Neck=(4,0,-3),Head=(5-8*sg+8*out,16*lk,-9-2*lk)),arms=a,feet={1:(.03,0,.03,16,-16*tap),-1:(0,0,0,6,0)},tail=tail(t,w*3,7,lift=0),ears=both(lambda s:(0,0,-20-6*out)),braid=(2*out,0),skirt=(0,1)),face(eyeSquint_B=.55,eyeBlink_B=max(.28+.3*out,blink(t,[2.5,5.6])),cheekPuff=sg*(1-out),mouthFrown_B=.55,mouthFunnel=.5*out,browInnerUp=.5,eyeLookOut_L=max(0,lk)*.8,eyeLookIn_R=max(0,lk)*.8,eyeLookIn_L=max(0,-lk)*.8,eyeLookOut_R=max(0,-lk)*.8,eyeLookUp_B=.5*sg)
def wave(t,T):
    f=K(t,[(0,0),(.6,1),(T-.65,1),(T,0)]);v=S(2*pi*2*(t-.5))*f;hop=abs(S(2*pi*1*t))*f
    a=arm_dir(1,(.80,.38,.15),(.28+.38*v,1,.2),(.22+.55*v,1,.12),(0,.05,1));o=paw(-1,.09,1.13,.15,(-.6,.2,.7),(0,-1,.1))
    return dict(hips=(-.018*f,-.01-.014*hop,0),rot=dict(Hips=(0,0,-3*f),Spine=(0,2*f,3*f),Chest=(0,3*f,3*f),Head=(-2*f,2*f,-10*f+2*v)),arms={1:mix(relaxed(1),a,f),-1:mix(relaxed(-1),o,f)},feet={1:(.01,0,0,6,0),-1:(0,0,0,6,0)},tail=tail(t,2*pi*3/T,14),ears=both(lambda s:(0,0,-8*hop)),braid=(3*hop,3*v),skirt=(0,2*v)),face(mouthSmile_B=.5+.4*f,jawOpen=.65*f,eyeBlink_B=K(t,[(1.3,0),(1.42,1),(2.1,1),(2.22,0)]),browInnerUp=.5*f)
def yawn(t,T):
    f=K(t,[(.3,0),(1.6,1),(3.0,1),(3.8,0)]);y=K(t,[(.6,0),(1.5,1),(2.8,1),(3.4,0)]);r=K(t,[(3.8,0),(4.4,1),(5.0,1),(5.8,0)]);tr=.6*S(26*t)*f
    st=both(lambda s:arm_dir(s,(.36 if s>0 else .5,.95,-.05),(.0 if s>0 else .25,1,.0),(.0,1,0),(0,0,1)));rub=paw(1,.085,1.355,.165,(-.45,.75,-.1),(-.2,0,-1));md=paw(1,.12,1.14,.20,(-.55,.25,.6),(-.5,-.3,-.6))
    a={1:(lambda A0:mix(A0,md,2*r) if r<.5 else mix(md,rub+np.array([[0,0,0],[.12*S(16*t)*r,0,0],[0,0,0],[0,0,0]]),2*r-1))(mix(relaxed(1),st[1],f)),-1:mix(relaxed(-1),st[-1],f)}
    return dict(hips=(0,-.012+.004*f,0),rot=dict(Hips=(0,0,3*f),Spine=(-5*f+tr,0,-4*f),Chest=(-6*f+5*r,0,-4*f),Neck=(-4*f,0,0),Head=(-9*f+7*r,0,-4*f+6*r)),arms=a,tail=tail(t,2*pi*2/T,8,lift=0),ears=both(lambda s:(0,0,-26*y)),braid=(0,2*f)),face(jawOpen=.95*y,mouthFunnel=.35*y,eyeBlink_B=max(y,min(1,1.6*r),blink(t,[.25])),browInnerUp=.8*y,mouthSmile_B=.3*(1-y),cheekSquint_B=.4*y)
def nyan(t,T):
    b=S(2*pi*2*t/T*2);f=1;h=.5+.5*b
    a={1:arm_ik(1,(.185,1.36,.13),(1,-.8,0),(0,S(.7-1.5*h),C_(.7-1.5*h)),(0,-C_(.7-1.5*h),S(.7-1.5*h))),-1:paw(-1,.10,1.13,.17)}
    return dict(hips=(.02,-.014-.012*h,0),rot=dict(Hips=(0,-6,4),Spine=(3,0,-4),Chest=(2,4,-4),Head=(3,6,12+2*b)),arms=a,feet={1:(0,.043,-.09,4,26),-1:(-.03,0,0,4,0)},tail=tail(t,2*pi*2/T,12,base=4),ears=both(lambda s:(0,0,-6*h)),braid=(2*h,2*b)),face(mouthSmile_B=1,jawOpen=.3+.25*h,eyeBlink_L=K(t,[(.4,0),(.55,1),(T-.55,1),(T-.4,0)]),browInnerUp=.4)
def cheer(t,T):
    u=(t/(T/2))%1;cr=K(u,[(0,0),(.2,1),(.36,0),(.72,0),(.86,.85),(1,0)]);up=.17*max(0,4*np.clip((u-.34)/.42,0,1)*(1-np.clip((u-.34)/.42,0,1)));f=K(u,[(.06,0),(.36,1),(.66,1),(1,0)])
    lo=both(lambda s:arm_dir(s,(.65,-.7,-.25),(.5,-.75,.35),(.4,-.7,.4),(-.8,-.4,.1)));hi=both(lambda s:arm_dir(s,(.62,.85,.08),(.30,1,.05),(.25,1,0),(0,0,1)))
    return dict(hips=(0,-.012-.10*cr+up,0),rot=dict(Spine=(9*cr-4*f,0,0),Chest=(7*cr-5*f,0,0),Head=(-4*cr-5*f,0,0)),arms={s:mix(lo[s],hi[s],f) for s in(1,-1)},feet=both(lambda s:(.015,up*(.92 if up else 0),-.02*(up>0)*up/.17,8,up/.17*24)),tail=tail(t,2*pi/(T/2),14),ears=both(lambda s:(0,0,-22*cr+4*f)),braid=(0,(-14*up/.17)*0+6*cr),flare=-3*f),face(mouthSmile_B=.6+.4*f,jawOpen=.2+.8*f,eyeWide_B=.4*cr,eyeBlink_B=f,browInnerUp=.6*f)
def shy(t,T):
    w=2*pi/T;x=S(2*w*t);pk=K(t,[(1.8,0),(2.1,1),(2.9,1),(3.2,0)]);wr=.012*S(6*w*t)
    a={1:arm_ik(1,(.015+wr,1.0,.20),(1,-.4,-.2),(-.75,-.55,.3),(0,-.3,-.9)),-1:arm_ik(-1,(.015-wr,.985,.185),(1,-.4,-.2),(-.75,-.55,.3),(0,-.3,-.9))}
    return dict(hips=(.012*x,-.014,0),rot=dict(Hips=(0,9*x,1.5*x),Spine=(4,3*x,0),Chest=(5,3*x,0),Neck=(4,0,0),Head=(9-7*pk,-16*(1-pk)-3*x,7)),arms=a,feet={1:(-.03,0,0,-14,0),-1:(-.03,0,0,-14,0)},tail=tail(t,2*w,10,base=-6),ears=both(lambda s:(0,0,-32+12*pk)),braid=(0,-3*x),skirt=(0,-3*S(2*w*t-.6))),face(eyeLookDown_B=.7*(1-pk),eyeLookOut_R=.8*(1-pk),eyeLookIn_L=.8*(1-pk),eyeSquint_B=.3,browInnerUp=1,mouthPucker=.35,mouthSmile_B=.45,cheekSquint_B=.5,eyeBlink_B=blink(t,[1.75,3.3]))
def pout(t,T):
    st=max(0,S(2*pi*t/(T/4)))**2*K(t,[(0,0),(.1,1),(T*.5,1),(T*.52,0)]);h=K(t,[(T*.5,0),(T*.6,1),(T*.86,1),(T,0)])
    a=both(lambda s:arm_dir(s,(.92,-.52,-.18),(-.62,-.72,.30),(-.75,-.25,.6),(-.3,-.8,-.5)))
    return dict(hips=(-.015,-.014-.012*st,0),rot=dict(Hips=(0,0,-2),Spine=(4+3*st,0,1),Chest=(3+2*st,6*h,1),Head=(3+4*st-9*h,24*h,-4*h)),arms=a,feet={1:(.02,.055*st,.01,12,0),-1:(.02,0,0,12,0)},tail=tail(t,2*pi*4/T,17),ears=both(lambda s:(0,0,-24)),braid=(5*st,4*h),flare=2*st),face(browDown_B=1,cheekPuff=.9,mouthPucker=.4,mouthFrown_B=.4,eyeSquint_B=.35,eyeBlink_B=h)
def walk(t,T):
    w=2*pi/T;L=lambda s:w*t+(0 if s>0 else pi)
    pt=lambda s:14*max(0,-S(L(s)-.5))*max(0,C_(L(s)+.6))-7*max(0,S(L(s)))*max(0,C_(L(s)))
    ft=both(lambda s:(-.01,.050*max(0,C_(L(s)))**1.3+abs(S(pt(s)*d2))*(.135 if pt(s)>0 else .09),.085*S(L(s)),2,pt(s)))
    ar=both(lambda s:arm_dir(s,(.46,-.88,-.30*S(L(s))),(.48,-.80,.25-.30*S(L(s))),(.45,-.8,.3-.2*S(L(s))),(-.9,-.42,0)))
    b=C_(2*w*t);return dict(hips=(.012*C_(w*t),-.028+.010*b,0),rot=dict(Hips=(2,-6*S(w*t),2*C_(w*t)),Spine=(2,5*S(w*t),-2*C_(w*t)),Chest=(1,6*S(w*t),0),Head=(-2,-4*S(w*t),3*C_(w*t))),arms=ar,feet=ft,tail=tail(t,w,12),ears=both(lambda s:(0,0,-5+4*b)),braid=(4*b,-4*C_(w*t-.6)),skirt=(0,-3*C_(w*t-.6))),face(mouthSmile_B=.8,jawOpen=.15)
def bow(t,T):
    f=K(t,[(.4,0),(1.1,1),(1.9,1),(2.7,0)]);h=K(t,[(0,0),(.6,1),(2.6,1),(T,0)])
    a=both(lambda s:mix(relaxed(s),arm_ik(s,(.03,.985,.19),(1,-.4,-.2),(-.7,-.6,.3),(0,-.3,-.9)),h))
    return dict(hips=(0,-.010,-.035*f),rot=dict(Hips=(10*f,0,0),Spine=(11*f,0,0),Chest=(10*f,0,0),Neck=(4*f,0,0),Head=(5*f,0,4*h*(1-f))),arms=a,feet=both(lambda s:(-.02*0,0,0,0,0)),tail=tail(t,2*pi*2/T,9),ears=both(lambda s:(0,0,-15*f)),braid=(0,0)),face(eyeBlink_B=f,mouthSmile_B=.7,browInnerUp=.3)
A=dict(Idle=(idle,4),Cute_Dance=(dance,4),Paw_Groove=(groove,4),Sleep=(sleep,6),Bored=(bored,8),Wave=(wave,3),Yawn_Stretch=(yawn,6),Nyan_Pose=(nyan,3),Cheer=(cheer,2),Shy=(shy,4),Pout=(pout,4),Walk=(walk,1),Bow=(bow,3.2))
def place(P,O,W,q):
    # optional: 'ground' = height of the lowest shoe point, 'turn' = whole-body spin in degrees
    if 'ground' in P:O=O+np.array([0,P['ground']-min(skin(n,O,W)[:,1].min() for n in('Shoe_L','Shoe_R')),0])
    if 'turn' in P:R=E(0,P['turn'],0);O=O@R.T;W=R@W;q=q.copy();q[0]=R@q[0]
    return O,W,q
def bake(nm):
    PREV.clear();f,T=A[nm];n=int(round(T*FPS));Q,H,F,O_,W_=[],[],[],[],[]
    for i in range(n+1):
        P,fc=f((i%n)/FPS if nm not in() else i/FPS,T);O,W,q=place(P,*solve(P));Q.append(q);H.append(O[0]);F.append(fc);O_.append(O);W_.append(W)
    return nm,(T,np.array(Q),np.array(H),F),np.array(O_),np.array(W_)
if __name__=='__main__':
    import sys;from multiprocessing import Pool
    with Pool(4) as po:res=po.map(bake,A)
    write(sys.argv[1],{r[0]:r[1] for r in res})
    b=[q for q in res if q[0]=='Sleep'][0];print('Sleep lowest per part (cm):',{p_:round(min(skin(p_,b[2][i],b[3][i])[:,1].min() for i in range(0,181,30))*100,1) for p_ in PARTS})
    print("anim          lowest point(cm)  biggest turn in one frame   loop gap(deg)")
    for nm,(T,Q,H,F),O,W in res:
        ps=('Shoe_L','Shoe_R')+(('Hair','Arm_L','Arm_R','Ear_L','Ear_R','Skirt','Leg_R','Leg_L','Tail','Torso','Braid_L','Headdress') if nm=='Sleep' else ())
        lo=min((skin(p_,O[i],W[i])[:,1].min(),p_) for i in range(0,len(Q),max(1,len(Q)//12)) for p_ in ps)
        g=lambda a,b:np.degrees(np.arccos(np.clip((np.einsum('...ji,...ji->...',a,b)-1)/2,-1,1)));an=g(Q[:-1],Q[1:]);k=np.unravel_index(an.argmax(),an.shape);print(f"{nm:13} {lo[0]*100:6.1f} {lo[1]:9} {an.max():6.1f} {BN[k[1]]} @{k[0]/30:.2f}s   {g(Q[0],Q[-1]).max():.1f}")
