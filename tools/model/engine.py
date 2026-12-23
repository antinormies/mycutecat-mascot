import numpy as np
R_=dict(np.load('rig.npz'));BN=[str(b) for b in R_['BN']];BP=R_['BP'];PA=R_['PA'];ix=BN.index;NB=len(BN);FPS=30
n_=lambda v:np.asarray(v,float)/max(np.linalg.norm(v),1e-9);d2=np.pi/180
def E(x=0,y=0,z=0):
    x,y,z=x*d2,y*d2,z*d2;cx,sx,cy,sy,cz,sz=np.cos(x),np.sin(x),np.cos(y),np.sin(y),np.cos(z),np.sin(z)
    return np.array([[cy,0,sy],[0,1,0],[-sy,0,cy]])@np.array([[1,0,0],[0,cx,-sx],[0,sx,cx]])@np.array([[cz,-sz,0],[sz,cz,0],[0,0,1]])
def AX(a,t):
    a=n_(a);K=np.array([[0,-a[2],a[1]],[a[2],0,-a[0]],[-a[1],a[0],0]]);return np.eye(3)+np.sin(t)*K+(1-np.cos(t))*K@K
def MR(a,b,f=1.):
    a,b=n_(a),n_(b);c=np.cross(a,b);s=np.linalg.norm(c)
    return np.eye(3) if s<1e-8 else AX(c,np.arctan2(s,a@b)*f)
def FR(d,n):
    d=n_(d);n=n_(np.asarray(n)-d*(np.asarray(n)@d));return np.stack([d,n,np.cross(d,n)],1)
def q_of(M):
    K=np.array([[M[0,0]-M[1,1]-M[2,2],0,0,0],[M[0,1]+M[1,0],M[1,1]-M[0,0]-M[2,2],0,0],[M[0,2]+M[2,0],M[1,2]+M[2,1],M[2,2]-M[0,0]-M[1,1],0],[M[2,1]-M[1,2],M[0,2]-M[2,0],M[1,0]-M[0,1],M.trace()]])/3
    w,v=np.linalg.eigh(K,UPLO='L');q=v[:,3];return q  # xyzw
sm=lambda t:t*t*(3-2*t)
def K(t,keys):
    ts=[k[0] for k in keys]
    if t<=ts[0]:return np.asarray(keys[0][1],float)
    for (a,u),(b,v) in zip(keys[:-1],keys[1:]):
        if t<=b:f=sm((t-a)/(b-a));return np.asarray(u,float)*(1-f)+np.asarray(v,float)*f
    return np.asarray(keys[-1][1],float)
SD={1:'Left',-1:'Right'};p=lambda n:BP[ix(n)]
ARM={s:dict(S=p(SD[s]+'UpperArm'),E=p(SD[s]+'LowerArm'),W=p(SD[s]+'Hand')) for s in(1,-1)}
def ik(S,T,l1,l2,pole):
    d=T-S;L=np.clip(np.linalg.norm(d),abs(l1-l2)+.01,(l1+l2)*.998);d=n_(d);a=(l1*l1-l2*l2+L*L)/(2*L);h=np.sqrt(max(l1*l1-a*a,0));q=n_(np.asarray(pole)-d*(np.asarray(pole)@d));M=S+d*a+q*h;return M,S+d*L
def arm_dir(s,U,F,H=None,N=None):
    U,F=[n_(np.array(v,float)*[s,1,1]) for v in(U,F)];H=F if H is None else n_(np.array(H,float)*[s,1,1]);N=np.array([-1,0,0.] if N is None else N,float)*[s,1,1];return np.stack([U,F,H,N])
def arm_ik(s,T,pole=(1,-.6,-.3),H=None,N=None):
    a=ARM[s];l1=np.linalg.norm(a['E']-a['S']);l2=np.linalg.norm(a['W']-a['E']);T=np.array(T,float)*[s,1,1];e,w=ik(a['S'],T,l1,l2,np.array(pole,float)*[s,1,1]);r=arm_dir(s,(e-a['S'])*[s,1,1],(w-e)*[s,1,1],H,N);return r
def relaxed(s,k=0):return arm_dir(s,(.50,-.86,-.02+k),(.56,-.80,.18+k),(.42,-.90,.12),(-.9,-.42,0))
KNEE={s:np.linalg.norm(p(SD[s]+'LowerLeg')-p(SD[s]+'UpperLeg')) for s in(1,-1)};SHIN={s:np.linalg.norm(p(SD[s]+'Foot')-p(SD[s]+'LowerLeg')) for s in(1,-1)}
PREV={}
def solve(P):
    """P: hips(dx,dy,dz) rot{bone:(x,y,z)} arms{s:4x3} feet{s:(dx,dy,dz,yaw,pitch)} or legs{s:(thigh,shin,footpitch)} tail(list of xyz) ears braid"""
    rot=P.get('rot',{});W=[None]*NB;O=[None]*NB;Lq=[np.eye(3)]*NB
    def put(n,Rw):
        i=ix(n);a=PA[i]
        if a<0:O[i]=BP[i]+np.array(P.get('hips',(0,0,0)),float)
        else:O[i]=O[a]+W[a]@(BP[i]-BP[a])
        W[i]=Rw
    loc=lambda n:E(*rot.get(n,(0,0,0)));put('Hips',loc('Hips'))
    for a,b in(('Spine','Hips'),('Chest','Spine'),('Neck','Chest'),('Head','Neck')):put(a,W[ix(b)]@loc(a))
    H=W[ix('Hips')];C=W[ix('Chest')]
    for s in(1,-1):
        q=SD[s];U,F,Hd,Nm=[C@n_(v) for v in P.get('arms',{}).get(s,relaxed(s))];a=ARM[s];u0,f0=n_(a['E']-a['S']),n_(a['W']-a['E']);el=(C.T@U)[1]
        put(q+'Shoulder',C@E(0,0,s*(np.clip((el+.6)*16,0,26)+P.get('shrug',0))));B=W[ix(q+'Shoulder')];Ru=MR(B@u0,U)@B;put(q+'UpperArm',Ru);Rf=MR(Ru@f0,F)@Ru
        h0,n0=np.array([s,-.08,0.]),np.array([0,-1.,0]);Rh=FR(Hd,Nm)@FR(h0,n0).T;rel=Rf.T@Rh;v=np.array([rel[2,1]-rel[1,2],rel[0,2]-rel[2,0],rel[1,0]-rel[0,1]]);qx=q_of(rel);tw=2*np.arctan2(qx[:3]@f0,qx[3]);tw=(tw+np.pi)%(2*np.pi)-np.pi;tw+=2*np.pi*np.round((PREV.get(s,0)-tw)/(2*np.pi));PREV[s]=tw
        Ru2=Ru@AX(u0,tw*.2);W[ix(q+'UpperArm')]=Ru2;put(q+'LowerArm',Rf@AX(f0,tw*.65));put(q+'Hand',Rh)
        t0,k0,f_=p(q+'UpperLeg'),p(q+'LowerLeg'),p(q+'Foot');hp=O[0]+H@(t0-BP[0])
        if 'legs' in P:
            th,sh,fp=P['legs'][s];T=H@n_(np.array(th,float)*[s,1,1]);G=H@n_(np.array(sh,float)*[s,1,1]);foot=None
        else:
            dx,dy,dz,yw,pt=P.get('feet',{}).get(s,(0,0,0,0,0));foot=E(pt,yw*s,0);tg=f_+np.array([dx*s,dy,dz]);kn,an=ik(hp,tg,KNEE[s],SHIN[s],E(0,yw*s,0)@np.array([.05*s,0,1.])+H@np.array([0,0,.2]));T,G=n_(kn-hp),n_(an-kn)
        Rt=MR(H@n_(k0-t0),T)@H;put(q+'UpperLeg',Rt);Rs=MR(Rt@n_(f_-k0),G)@Rt;put(q+'LowerLeg',Rs);put(q+'Foot',Rs@E(fp,0,0) if foot is None else foot);put(q+'Toes',W[ix(q+'Foot')]@loc(q+'Toes'))
    HW=W[ix('Head')];g=HW.T@np.array([0,-1.,0]);g=n_(g+np.array([0,-.35,0]))
    for s,n in((1,'L'),(-1,'R')):
        e=P.get('ears',{}).get(s,(0,0,0));put('Ear_'+n,HW@E(e[0],e[1]*s,e[2]*s));sw=P.get('braid',(0,0));q=MR([0,-1,0],g,P.get('hang',.75));put('Braid1_'+n,HW@q@E(sw[0],0,sw[1]+P.get('bz',{}).get(s,0)));put('Braid2_'+n,W[ix('Braid1_'+n)]@E(sw[0]*1.3,0,sw[1]*1.3))
    M=H
    for k in range(6):
        M=M@E(*P.get('tail',[(0,0,0)]*6)[k]);put(f'Tail{k+1}',M)
    th={s:H.T@(O[ix(SD[s]+'LowerLeg')]-O[ix(SD[s]+'UpperLeg')])/KNEE[s] for s in(1,-1)}
    for k in range(8):
        a=k*np.pi/4;o=np.array([np.sin(a),0,np.cos(a)]);tl=0
        for s in(1,-1):
            side=np.clip(.75+o[0]*s*1.2,0,1);an=np.arctan2(th[s]@o,max(-th[s][1],.0)+.02)/d2;tl=max(tl,(an-10)*side)
        tl=min(tl,34)+P.get('flare',0);ax=np.cross([0,-1,0],o);hw=O[0]+H@(BP[ix(f'Skirt{k}')]-BP[0]);t_=tl
        while t_>-75 and min((hw+H@AX(ax,t_*d2)@v)[1] for v in(o*.14+np.array([0,-.21,0]),o*.20+np.array([0,-.32,0])))<.02:t_-=3
        sway=P.get('skirt',(0,0));put(f'Skirt{k}',H@AX(ax,t_*d2)@E(sway[0],0,sway[1]))
    for i in range(NB):Lq[i]=W[i] if PA[i]<0 else W[PA[i]].T@W[i]
    return np.array(O),np.array(W),np.array(Lq)
def skin(n,O,W):
    P=R_[n+'.P'];J=R_[n+'.J'].astype(int);w=R_[n+'.W'];A=W[J];return np.einsum('vk,vki->vi',w,np.einsum('vkij,vkj->vki',A,P[:,None]-BP[J])+O[J])
