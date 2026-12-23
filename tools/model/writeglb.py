import json,struct;from engine import *;from lib import *
PARTS=['Face','Hair','Ear_L','Ear_R','Headdress','Braid_L','Braid_R','Torso','Arm_L','Arm_R','Skirt','Tail','Leg_L','Leg_R','Shoe_L','Shoe_R']
def write(path,anims,default='jawOpen'):
    g,B=load('v5.glb');ex=g['meshes'][0]['extras'];names=ex['targetNames'];blob=bytearray()
    G=dict(asset={'version':'2.0','generator':'cat rig builder'},scene=0,scenes=[{'nodes':[0]}],nodes=[],meshes=[],accessors=[],bufferViews=[],skins=[],animations=[],materials=g['materials'],textures=g['textures'],samplers=g['samplers'],images=[])
    def view(b,t=None):
        while len(blob)%4:blob.append(0)
        v={'buffer':0,'byteOffset':len(blob),'byteLength':len(b)};blob.extend(b)
        if t:v['target']=t
        G['bufferViews'].append(v);return len(G['bufferViews'])-1
    CT={'f':(5126,'<f4'),'I':(5125,'<u4'),'H':(5123,'<u2'),'B':(5121,'u1')}
    def put(a,c,ty,t=None,mm=False):
        a=np.ascontiguousarray(np.asarray(a).astype(CT[c][1]));q={'bufferView':view(a.tobytes(),t),'componentType':CT[c][0],'count':len(a),'type':ty}
        if mm:q['min']=np.atleast_1d(a.min(0)).tolist();q['max']=np.atleast_1d(a.max(0)).tolist()
        G['accessors'].append(q);return len(G['accessors'])-1
    for i in g['images']:
        G['images'].append({'name':i['name'],'mimeType':i['mimeType'],'bufferView':view(open(f"fix{len(G['images'])}.png",'rb').read())})
    G['materials'][0]['name']='Cat'
    G['images'].append({'name':'dark_parts','mimeType':'image/jpeg','bufferView':view(open('dark.jpg','rb').read())});G['textures']=G['textures']+[{**G['textures'][1],'source':len(G['images'])-1}]
    mt=json.loads(json.dumps(G['materials'][0]));mt['name']='Cat_dark';mt['pbrMetallicRoughness']['baseColorTexture']={'index':len(G['textures'])-1};G['materials'].append(mt)
    ch=lambda i:[1+k for k in range(NB) if PA[k]==i]
    G['nodes'].append({'name':'Cat','children':[1+NB+k for k in range(len(PARTS))]+[1]})
    for i in range(NB):
        n={'name':BN[i].replace('Ear_','EarBone_'),'translation':(BP[i]-(BP[PA[i]] if PA[i]>=0 else 0)).tolist(),'rotation':[0,0,0,1]}
        if ch(i):n['children']=ch(i)
        G['nodes'].append(n)
    ibm=np.tile(np.eye(4),(NB,1,1));ibm[:,3,:3]=-BP;G['skins'].append({'name':'CatRig','joints':list(range(1,NB+1)),'skeleton':1,'inverseBindMatrices':put(ibm.reshape(NB,16),'f','MAT4')})
    for k,n in enumerate(PARTS):
        f=lambda q:R_[f'{n}.{q}'];w=f('W').astype('f4');w/=w.sum(1,keepdims=True);jj=np.where(w>0,f('J'),0);N=f('N');N=N/np.linalg.norm(N,axis=1,keepdims=True);nv=len(w);big=nv>65534
        pr={'attributes':{'POSITION':put(f('P'),'f','VEC3',34962,True),'NORMAL':put(N,'f','VEC3',34962),'TEXCOORD_0':put(f('U'),'f','VEC2',34962),'JOINTS_0':put(jj,'B','VEC4',34962),'WEIGHTS_0':put(w,'f','VEC4',34962)},'indices':put(f('I').reshape(-1),'I' if big else 'H','SCALAR',34963),'material':int(n in('Hair','Braid_L','Braid_R','Tail','Leg_L','Leg_R'))};m={'name':n,'primitives':[pr]}
        if n=='Face':
            D=f('D').reshape(nv,-1,3).transpose(1,0,2)
            def sparse(d):
                z=np.nonzero(np.abs(d).max(1)>2e-6)[0];v=d[z].astype('f4');q={'componentType':5126,'count':nv,'type':'VEC3','min':np.minimum(v.min(0),0).tolist(),'max':np.maximum(v.max(0),0).tolist(),'sparse':{'count':len(z),'indices':{'bufferView':view(z.astype('<u4').tobytes()),'componentType':5125},'values':{'bufferView':view(v.tobytes())}}};G['accessors'].append(q);return len(G['accessors'])-1
            G['accessors'].append({'componentType':5126,'count':nv,'type':'VEC3'});zn=len(G['accessors'])-1;jn=sparse(f('dN'));pr['targets']=[{'POSITION':sparse(D[i]),'NORMAL':jn if q=='jawOpen' else zn} for i,q in enumerate(names)]
            m['weights']=[float(q==default) for q in names];P=f('P').astype('f4');I=f('I');g0,B0=load('v5.glb');P0=acc(g0,B0,g0['meshes'][0]['primitives'][0]['attributes']['POSITION'])
            c=P[I].mean(1);ids=[];wts=[]
            for t,u in zip(ex['landmark_coordinate_ids'],ex['landmark_coordinate_weights']):
                q=np.array(u)@P0[t];near=np.argsort(((c-q)**2).sum(1))[:40];best=(9,)
                for t2 in near:
                    a,b,e=P[I[t2]].astype(float);A=np.stack([b-a,e-a],1);uv=np.linalg.lstsq(A,q-a,rcond=None)[0];l=np.clip([1-uv.sum(),*uv],0,1);l=l/l.sum();d=np.linalg.norm(l@P[I[t2]]-q)
                    if d<best[0]:best=(d,t2,l)
                ids.append(I[best[1]].tolist());wts.append([round(float(v),5) for v in best[2]])
            m['extras']=dict(targetNames=names,landmark_names=ex['landmark_names'],landmark_coordinate_ids=ids,landmark_coordinate_weights=wts)
        G['meshes'].append(m);G['nodes'].append({'name':n,'mesh':k,'skin':0})
    fn=1+NB+PARTS.index('Face')
    for nm,(T,Q,H,F) in anims.items():
        ti=put(np.arange(len(Q))/FPS,'f','SCALAR',None,True);a={'name':nm,'channels':[],'samplers':[]}
        def chn(node,path,o):a['samplers'].append({'input':ti,'output':o,'interpolation':'LINEAR'});a['channels'].append({'sampler':len(a['samplers'])-1,'target':{'node':node,'path':path}})
        chn(1,'translation',put(H,'f','VEC3'))
        for i in range(NB):
            q=np.array([q_of(M) for M in Q[:,i]])
            for j in range(1,len(q)):
                if q[j]@q[j-1]<0:q[j]*=-1
            chn(i+1,'rotation',put(q/np.linalg.norm(q,axis=1,keepdims=True),'f','VEC4'))
        chn(fn,'weights',put(np.array([[f.get(n,0) for n in names] for f in F]).reshape(-1),'f','SCALAR'));G['animations'].append(a)
    while len(blob)%4:blob.append(0)
    G['buffers']=[{'byteLength':len(blob)}];js=json.dumps(G,separators=(',',':')).encode();js+=b' '*(-len(js)%4)
    open(path,'wb').write(b'glTF'+struct.pack('<II',2,28+len(js)+len(blob))+struct.pack('<I',len(js))+b'JSON'+js+struct.pack('<I',len(blob))+b'BIN\0'+blob)
