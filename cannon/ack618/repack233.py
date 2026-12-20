"""Rebuild test233 on the complete test232 ramdisk."""
import gzip, struct, subprocess, tempfile
from pathlib import Path
import pack_phone_probe as p
from pack_boot import read_cpio, write_cpio, entry
import sys

def build(base, drm, dest):
    b = base.read_bytes()
    p.require(p.sha(b) == 'fdadb8eefe25e7a4ed9a0a95bd80e37b195618340d628fefba77aaffb485210f', 'wrong base')
    info, x = p.boot_parts(b)
    orig = read_cpio(gzip.decompress(x['ramdisk']))
    key = 'lib/modules/mediatek-drm.ko'
    load = orig['lib/modules/modules.load'][1].decode().splitlines()
    required = set('mediatek-drm wlan_drv_gen4m wmt_chrdev_wifi wmt_drv btif_drv emimpu cfg80211 rfkill ccci_ccif ccci_dpmaif ccci_auxadc ccci_util_lib ccci_md_all ccmni'.split())
    p.require(required <= {Path(n).stem for n in load}, 'incomplete load list')
    for n in ['kernelsu.ko','ksu_config','cannon-init'] + ['lib/modules/'+m for m in load]:
        p.require(bool(orig[n][1]), n)
    def field(path, name):
        return subprocess.check_output(['modinfo','-F',name,path]).strip()
    with tempfile.TemporaryDirectory() as td:
        old = Path(td)/'old.ko'
        old.write_bytes(orig[key][1])
        for f in ('vermagic','depends','name'):
            p.require(field(old,f) == field(drm,f), f)
    e = orig.copy()
    e[key] = (orig[key][0].copy(),drm.read_bytes())
    p.require(e[key][1]!=orig[key][1], 'unchanged DRM')
    e['TRAILER!!!'] = entry(0)
    ram = gzip.compress(write_cpio(e),mtime=0)
    page = info['page_size']
    hdr = bytearray(b[:page])
    struct.pack_into('<I',hdr,16,len(ram))
    import hashlib
    h = hashlib.sha1()
    payload = bytearray()
    for part in (x['kernel'],ram,b'',b'',x['dtb']):
        h.update(part+struct.pack('<I',len(part)))
        payload.extend(part+bytes(-len(part)%page))
    hdr[576:608] = h.digest()+bytes(12)
    img = bytes(hdr+payload)
    _, parts = p.boot_parts(img)
    p.require(len(img)<=67108864 and parts==dict(x,ramdisk=ram),'boot layout')
    final = read_cpio(gzip.decompress(parts['ramdisk']))
    p.require(final.keys()==orig.keys() and final[key][1]==drm.read_bytes(),'payload')
    for k in orig:
        p.require(orig[k][0][1:4]==final[k][0][1:4] and (k==key or orig[k][1]==final[k][1]), k)
    with dest.open('xb') as f:
        f.write(img)
    print(len(load),len(img),p.sha(img))
if __name__=='__main__':
    build(*map(Path,sys.argv[1:]))
