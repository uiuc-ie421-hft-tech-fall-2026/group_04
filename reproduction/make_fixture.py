import struct as s
from pathlib import Path
root = Path('fixture/20250327'); root.mkdir(parents=True,exist_ok=True)
data=bytearray(); seq=0; levels={}; oid=1000; orders=[]
def packet(side,level,px,oid,qty,act,level_action,prio):
 global seq
 seq+=1; tick_time=1743082200000000000+seq*1000000
 key=side,level
 levels.setdefault(key,{})[oid]=qty
 le=s.pack('<qiiiiBBc',px,sum(levels[key].values()),4916,seq,len(levels[key]),level,level_action,side.encode())
 order=s.pack('<QQiBB',oid,prio,qty,1,act)
 body=s.pack('<QB',tick_time,128)+s.pack('<HB',27,1)+le+s.pack('<H5xB',22,1)+order
 msg=s.pack('<HHHHH',len(body)+10,9,46,1,13)+body
 payload=s.pack('<IQ',seq,tick_time)+msg
 data.extend(s.pack('<QIHH',tick_time,0,0,len(payload))+payload)
for lev in range(1,11):
 for side in ['0','1']:
  px=int(6000*1e11)+(lev if side=='1' else 1-lev)*25000000000
  for j in range(4+(lev%3)):
   oid+=1; q=2+(oid*7)%14
   packet(side,lev,px,oid,q,0,0 if j==0 else 1,oid);orders.append((side,lev,px,oid,q))
for j in range(2000):
 side,lev,px,oid,q=orders[(j*17)%len(orders)]
 packet(side,lev,px,oid,1+(j*7+oid)%25,1,1,10000+j)
(root/'test.slim').write_bytes(data)
print('Constructed test packets:',seq)
