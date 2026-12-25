#!/usr/bin/env python3
"""Reproduce Cannon test256 from the full test254/test255 partition backups.

Run in a directory containing backup-boot.img and backup-vendor_boot.img.
Only this exact tested pair is accepted. The generic init and KernelSU
payload move into vendor_boot. No init_boot partition is used. Never
writes a device. The two output files form a matched set.
"""
from pathlib import Path
import gzip,hashlib,struct
root=Path.cwd()
def sha(b):return hashlib.sha256(b).hexdigest()
def rd(n):return (root/n).read_bytes()
def align(i):return (i+4095)&~4095
def pad(b):return b.ljust(align(len(b)),b'\0')
def u(b,i):return struct.unpack_from('<I',b,i)[0]
def save(n,x):
 p=root/n
 if not p.exists():
  with p.open('xb') as f:f.write(x)
 assert rd(n)==x
 print(n,len(x),sha(x))
b=rd('backup-boot.img')
v=rd('backup-vendor_boot.img')
if not __debug__:
 raise RuntimeError("Run without -O to enforce image checks")
assert sha(b)=='ccdf7f11775a84a1a731adacf9dfc97cbdec4776cdfcff444e58afb97ce79fc0'
assert sha(v)=='15edf55e79a8466fc8a2843cb458668a71555c251c1e268a2a779b1c4a13886f'
assert b[:8]==b'ANDROID!' and u(b,40)==3 and u(b,20)==1580
assert v[:8]==b'VNDRBOOT' and (u(v,8),u(v,12),u(v,2096))==(3,4096,2112)
k=b[4096:4096+u(b,8)]
off=4096+align(len(k))
g=b[off:off+u(b,12)]
r=v[4096:4096+u(v,24)]
off=4096+align(len(r))
dt=v[off:off+u(v,2100)]
assert dt[:4]==bytes.fromhex('d7b7ab1e') and dt[64:68]==bytes.fromhex('d00dfeed')
# LK copies the entire vendor region. Keep the two gzip members in the
# exact byte order previously passed to Linux by its v3 ramdisk helper.
ram=r+g
assert gzip.decompress(ram)==gzip.decompress(r)+gzip.decompress(g)
bh=bytearray(b[:1580])+bytes(4)
for i,val in [(12,0),(20,1584),(40,4),(1580,0)]:struct.pack_into('<I',bh,i,val)
boot=pad(bh)+pad(k)
# v4 table, one PLATFORM fragment covering the complete ramdisk.
table=struct.pack('<III32s16I',len(ram),0,1,b'',*([0]*16))
vh=bytearray(v[:2112])+struct.pack('<IIII',len(table),1,108,0)
for i,val in [(8,4),(24,len(ram)),(2096,2128)]:struct.pack_into('<I',vh,i,val)
vendor=pad(vh)+pad(ram)+pad(dt)+pad(table)
assert len(boot)<=len(b) and len(vendor)<=len(v)
assert boot[4096:4096+len(k)]==k and len(boot)==4096+align(len(k))
assert vendor[4096:4096+len(ram)]==ram
d=4096+align(len(ram))
assert vendor[d:d+len(dt)]==dt and vendor[d+align(len(dt)):]==pad(table)
save('test256-boot-v4.img',boot)
save('test256-vendor_boot-v4.img',vendor)
print('kernel',sha(k),'dt',sha(dt),'combined',len(ram),sha(ram))
