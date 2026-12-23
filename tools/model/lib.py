import struct,json,numpy as np
CT={5120:'i1',5121:'u1',5122:'<i2',5123:'<u2',5125:'<u4',5126:'<f4'};NC={'SCALAR':1,'VEC2':2,'VEC3':3,'VEC4':4,'MAT4':16}
def load(p):
    b=open(p,'rb').read();n=struct.unpack('<I',b[12:16])[0];return json.loads(b[20:20+n]),bytearray(b[28+n:])
def acc(g,B,i):
    a=g['accessors'][i];v=g['bufferViews'][a['bufferView']];o=v.get('byteOffset',0)+a.get('byteOffset',0);c=NC[a['type']];dt=np.dtype(CT[a['componentType']])
    st=v.get('byteStride')
    if st and st!=c*dt.itemsize:
        raw=np.frombuffer(bytes(B[o:o+st*(a['count']-1)+c*dt.itemsize]),'u1');return np.stack([np.frombuffer(raw[k*st:k*st+c*dt.itemsize].tobytes(),dt) for k in range(a['count'])])
    return np.frombuffer(bytes(B[o:o+a['count']*c*dt.itemsize]),dt).reshape(a['count'],c)
def world(g):
    M={}
    def loc(n):
        t=n.get('translation',[0,0,0]);x,y,z,w=n.get('rotation',[0,0,0,1]);s=n.get('scale',[1,1,1])
        R=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
        m=np.eye(4);m[:3,:3]=R*np.array(s);m[:3,3]=t;return m
    def rec(i,P):
        M[i]=P@loc(g['nodes'][i])
        for c in g['nodes'][i].get('children',[]):rec(c,M[i])
    for r in g['scenes'][g.get('scene',0)]['nodes']:rec(r,np.eye(4))
    return M
