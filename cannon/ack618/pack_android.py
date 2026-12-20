#!/usr/bin/env python3
"""Cannon Android ramdisk, unchanged official GKI Image, audited external modules."""
import gzip,hashlib,json,struct,subprocess,tempfile,argparse
from pathlib import Path
import pack_phone_probe as p
from pack_boot import pack, read_cpio, write_cpio, entry, guard_test_fstab
r=p.HERE
ap=argparse.ArgumentParser()
ap.add_argument('destination',nargs='?',default='test207')
ap.add_argument('--permissive',action='store_true')
ap.add_argument('--debug-adb',action='store_true')
ap.add_argument('--debug-policy',type=Path)
ap.add_argument('--base232',type=Path)
ap.add_argument('--drm-ko',type=Path)
opts=ap.parse_args()
if Path(opts.destination).name.startswith('test233'):
    if not opts.base232 or not opts.drm_ko:
        ap.error('test233 needs --base232 and --drm-ko to preserve the full device ramdisk')
    from repack233 import build
    build(opts.base232,opts.drm_ko,Path(opts.destination))
    raise SystemExit(0)
if opts.base232 or opts.drm_ko:
    ap.error('full ramdisk replacement is only supported for test233')
out=r/opts.destination
p.require(out.parent==r and out.name.startswith('test'),'Invalid output directory')
out.mkdir(exist_ok=True)
for name in ('modules.load','cannon-init'):
    if not (out/name).exists(): (out/name).write_bytes((r/'test207'/name).read_bytes())
io=p.GKI/'io/build-a/modules'
extras=list((p.VENDOR.parent/'gki-ko/ack-helpers').glob('*.ko'))+list((p.VENDOR.parent/'gki-ko/fscrypt-legacy').glob('*.ko'))
extras.append(p.VENDOR/'drivers/misc/mediatek/apusys/cannon_apusys_mdw.ko')
roots=(out/'modules.load').read_text().splitlines()
mods,ledger=p.module_payloads(io,[Path(n).stem for n in roots],extras)
stage=out/'modules';stage.mkdir(exist_ok=True)
manifest={'kernel_release':p.RELEASE,'modules':{}}
for name,data in mods:
    dest=stage/name;dest.write_bytes(data)
    subprocess.run(['llvm-strip-19','--strip-debug',str(dest)],check=True)
    manifest['modules'][p.normalize(dest.stem)]={'sha256':p.sha(dest.read_bytes())}
(stage/'modules.load').write_text(''.join(n+'\n' for n,_ in mods))
(stage/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
dt=out/'cannon.dtb';dt.write_bytes((p.BOARD/'out-cannon/cannon.dtb').read_bytes())
args=p.output('fdtget','-t','s',dt,'/chosen','bootargs').split()
args=[a for a in args if not a.startswith(('cannon.','mtk_wdt.cannon_','rdinit=','init='))]
# Retain early bring-up logs despite Android service/audit churn.
args=[a for a in args if not a.startswith('log_buf_len=')]+['log_buf_len=4M']
if opts.permissive:
    args=[a for a in args if not a.startswith('androidboot.selinux=')]+['androidboot.selinux=permissive']
# Existing userspace requires the old UDC name. Hardware remains actual MTU3.
subprocess.run(['fdtput','-t','s',dt,'/chosen','bootargs',' '.join(args)],check=True)
subprocess.run(['fdtput','-t','s',dt,'/mtu3_0@11200000','xiaomi,udc-name','musb-hdrc'],check=True)
_,_,overlay=p.dt_entry(p.pinned(p.GKI/'device/dtbo_cur_a17.img',p.DTBO))
ov=out/'overlay.dtbo';ov.write_bytes(overlay)
merged=out/'merged.dtb'
subprocess.run(['fdtoverlay','-i',dt,'-o',merged,ov],check=True)
p.require(p.output('fdtget','-t','s',merged,'/mtu3_0@11200000','xiaomi,udc-name')=='musb-hdrc','UDC binding lost')
stock=p.pinned(p.GKI/'device/boot_cur_a17.img',p.BOOT)
kernel=p.pinned(p.GKI/'dl/Image.gz',p.IMAGE)
boot=pack(stock,kernel,dt.read_bytes(),(out/'cannon-init').read_bytes(),stage)
# First-stage loader runs before Android creates /dev; GKI has no devtmpfs.
info,parts=p.boot_parts(boot)
entries=read_cpio(gzip.decompress(parts['ramdisk']))
if opts.debug_adb:
    # Standard AOSP debug ramdisk mechanism on an unlocked device.
    # Keep host authentication enabled; allow adb root for local diagnostics.
    p.require(opts.debug_policy is not None and opts.debug_policy.is_file(),'Debug init requires matching userdebug policy')
    entries['userdebug_plat_sepolicy.cil']=entry(0o100644,opts.debug_policy.read_bytes())
    entries['force_debuggable']=entry(0o100644)
    entries['adb_debug.prop']=entry(0o100644,b'ro.adb.secure=1\nro.debuggable=1\nro.secure=0\nro.force.debuggable=1\n')
entries['dev/console']=p.char_dev(5,1)
entries['dev/kmsg']=p.char_dev(1,11)
entries['dev/null']=p.char_dev(1,3)
entries['TRAILER!!!']=entry(0)
ram=gzip.compress(write_cpio(entries),mtime=0)
page=info['page_size'];hdr=bytearray(boot[:page])
if opts.permissive:
    cmd=[a for a in info['cmdline'].split() if not a.startswith('androidboot.selinux=')]
    cmd.append('androidboot.selinux=permissive')
    encoded=' '.join(cmd).encode()
    p.require(len(encoded)<512,'Header cmdline too long')
    hdr[64:576]=encoded.ljust(512,b'\0')

struct.pack_into('<I',hdr,16,len(ram))
h=hashlib.sha1()
for data in (kernel,ram,b'',b'',parts['dtb']):h.update(data);h.update(struct.pack('<I',len(data)))
hdr[576:608]=h.digest()+bytes(12)
image=bytearray(hdr)
for part in (kernel,ram,parts['dtb']):image.extend(part);image.extend(bytes(-len(image)%page))
check,checkparts=p.boot_parts(image)
p.require(checkparts['kernel']==kernel,'Official GKI changed')
p.require(len(image)<=0x4000000,'Boot too large')
e=read_cpio(gzip.decompress(checkparts['ramdisk']))
p.require(e['init'][1]==read_cpio(gzip.decompress(p.boot_parts(stock)[1]['ramdisk']))['init'][1],'Original init changed')
for name in manifest['modules']:
    fn=next(n for n,_ in mods if p.normalize(Path(n).stem)==name)
    p.require(p.sha(e['lib/modules/'+fn][1])==manifest['modules'][name]['sha256'],'Staged module changed')
dest=out/'boot.img'
with dest.open('xb') as f:f.write(image)
report=dict(status='host-verified-awaiting-device',kernel_release=p.RELEASE,kernel_sha256=p.IMAGE,boot_sha256=p.sha(image),bytes=len(image),modules=ledger,unchanged_dtbo=p.DTBO)
(out/'boot.json').write_text(json.dumps(report,indent=2)+'\n')
print('Android boot:',dest,len(image),'sha256',p.sha(image),'modules',len(mods))
