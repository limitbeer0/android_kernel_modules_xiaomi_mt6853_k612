#!/usr/bin/env python3
"""为 Cannon 真机打包只读诊断 boot。只生成文件，不执行任何设备命令。"""
import argparse
import os
import gzip
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = Path(os.environ.get('CANNON_TEST_WORK', '/home/lei/cannon/cannon-gki'))
ROOT = HERE.parent
GKI = ROOT / 'gki-6.18.39'
VENDOR = Path(__file__).resolve().parents[2] / 'kernel_device_modules-6.12'
BOARD = ROOT / 'K612/android_kernel_modules_xiaomi_mt6853_k612'
sys.path.insert(0, str(BOARD / 'cannon'))
from inspect_stock import boot_parts
from pack_boot import entry, read_cpio, write_cpio

BOOT = 'd7c2bbe6860bf87f48a5f657b78611768d096326e44320bab05cba511f33f5ae'
DTBO = '9e6c89478db0d56abdea67aaa34f00113b3a5818cdec8341b6e7aeb6dfac855f'
IMAGE = 'dd647ac31ce647ce98a3a2f7fc53635a4dff20e9a179f3065b6fdd18f27de53c'
RELEASE = '6.18.39-android17-6-g17b650a4e41b-ab17093686-4k'
ROOTS = ('clk-mt6853', 'clk-mt6853-impc', 'clk-mt6853-impe', 'clk-mt6853-impn',
         'clk-mt6853-imps', 'clk-mt6853-impw', 'clk-mt6853-impws', 'pinctrl-mt6853',
         'mtk-pmic-wrap', 'mt6397', 'mt6359p-regulator', 'rpmb-mtk-core', 'ufs-mt6853',
         'phy-mtk-tphy', 'mtu3', 'spi-mt65xx')
sha = lambda x: hashlib.sha256(x).hexdigest()
normalize = lambda s: s.replace('-', '_')


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def output(*argv):
    return subprocess.check_output([str(x) for x in argv], text=True).strip()


def pinned(path, want):
    data = path.read_bytes()
    require(sha(data) == want, f'指纹不符：{path}')
    return data


def crc_list(arg, path):
    if arg == '--show-exports':
        symbols = output('llvm-nm-19', '--defined-only', path)
        if not any('__ksymtab_' in line for line in symbols.splitlines()):
            return {}
    return {s: int(c, 16) for c, s in (l.split() for l in output('modprobe', arg, path).splitlines())}


def module_payloads(io, roots=None, extras=()):
    src = {}
    for line in (VENDOR / 'modules.order').read_text().splitlines():
        p = (VENDOR / line).with_suffix('.ko').resolve()
        require(p.is_relative_to(VENDOR.resolve()) and re.fullmatch(r'[\w-]+\.ko', p.name), f'模块路径异常：{p}')
        require(normalize(p.stem) not in src, f'重复模块：{p.name}')
        src[normalize(p.stem)] = p
    for name in ('mtu3', 'phy-mtk-tphy', 'spi-mt65xx', 'mtk_wdt'):
        if not (io / (name + '.ko')).exists(): continue
        require(normalize(name) not in src, f'重复提供者：{name}')
        src[normalize(name)] = io / (name + '.ko')
    for path in extras:
        k = normalize(path.stem)
        require(k not in src, f'重复提供者：{path}')
        src[k] = path
    core = {}
    for line in (GKI / 'dl/vmlinux.symvers').read_text().splitlines():
        crc, sym, provider, *_ = line.split(); require(provider == 'vmlinux', '官方符号表混入非核心提供者'); core[sym] = int(crc, 16)
    permitted = set((GKI / 'dl/abi_symbollist.raw').read_text().split())
    ordered, seen, exported, ledger = [], set(), {}, []
    def visit(k, ancestors=()):
        k = normalize(k)
        if k in seen: return
        require(k not in ancestors and k in src, f'模块缺失或循环依赖：{k}')
        path = src[k]
        for dep in filter(None, output('modinfo', '-F', 'depends', path).split(',')):
            visit(dep, ancestors + (k,))
        require(normalize(output('modinfo', '-F', 'name', path)) == k, f'模块名不符：{path}')
        vm = output('modinfo', '-F', 'vermagic', path).split()
        require(vm and vm[0] == RELEASE and 'modversions' in vm, f'并非目标内核模块：{path}')
        imports = crc_list('--show-modversions', path)
        require('module_layout' in imports, f'缺 module_layout CRC：{path}')
        strong = {p[0] for l in output('llvm-nm-19', '--undefined-only', '--format=posix', path).splitlines() if len(p := l.split()) >= 2 and p[1] == 'U'}
        require(strong <= imports.keys(), f'未核对版本的强导入：{path}: {strong-imports.keys()}')
        for s, crc in imports.items():
            good = exported.get(s) == crc or (s in permitted and core.get(s) == crc)
            require(good, f'{path.name} 的 {s} 不满足官方许可、提供者或 CRC')
        for s, crc in crc_list('--show-exports', path).items():
            require(s not in core and s not in exported, f'重复导出 {s}')
            exported[s] = crc
        data = path.read_bytes(); ordered.append((path.name, data)); seen.add(k)
        ledger.append(dict(name=path.name, sha256=sha(data), strong_imports=len(strong), checked_crcs=len(imports)))
    for root in ROOTS if roots is None else roots: visit(root)
    return ordered, ledger


def dt_entry(table):
    magic, total, head, esize, count, ep, _, ver = struct.unpack_from('>8I', table)
    require(magic == 0xd7b7ab1e and count == 1 and ver == 0 and 32 <= head <= ep and esize >= 32 and ep+esize <= total <= len(table), 'DT 表格式不符')
    n, off = struct.unpack_from('>2I', table, ep)
    require(ep+esize <= off and 40 <= n <= total-off and struct.unpack_from('>2I', table, off) == (0xd00dfeed, n), 'DT 表条目越界或内容不符')
    return ep, off, table[off:off+n]


def char_dev(major, minor):
    f, data = entry(0o020600); f[9:11] = [major, minor]; return f, data


def build(init, io, empty, dest):
    require(not dest.exists() and not dest.with_suffix('.json').exists(), '拒绝覆盖已有镜像或清单')
    stock = pinned(GKI/'device/boot_cur_a17.img', BOOT)
    dtbo = pinned(GKI/'device/dtbo_cur_a17.img', DTBO)
    kernel = pinned(GKI/'dl/Image.gz', IMAGE)
    elf = init.read_bytes(); require(len(elf)>=64 and elf[:6]==b'\x7fELF\x02\x01' and struct.unpack_from('<H',elf,18)[0]==183, 'init 必须是小端 AArch64 ELF64')
    ph = struct.unpack_from('<Q',elf,32)[0]; step,count = struct.unpack_from('<HH',elf,54)
    require(step>=56 and 0<count<256 and ph+step*count<=len(elf) and not any(struct.unpack_from('<I',elf,ph+i*step)[0] == 3 for i in range(count)), 'init 不是独立静态程序')
    require(b'CANNON_ACK618_STAGE1_V1' in elf, '不是指定诊断程序')
    arm = gzip.decompress(kernel); require(arm[56:60]==b'ARM\x64' and ('Linux version '+RELEASE+' ').encode() in arm, '官方内核版本不符')
    info,parts = boot_parts(stock); require(info['header_version']==2 and info['page_size']==2048 and not info['second_size'] and not parts.get('recovery_dtbo'), '安卓17 boot 的布局不匹配')
    d=zlib.decompressobj(31); d.decompress(parts['kernel']); require(d.eof and not d.unused_data, '当前 boot 并非仅 gzip 内核，不能猜测封装')
    modules, ledger = ([],[]) if empty else module_payloads(io)
    entries = {s:entry(0o40755) for s in ('dev','sys','proc','lib','lib/modules')}
    entries.update({'init':entry(0o100755,elf), 'dev/console':char_dev(5,1), 'dev/kmsg':char_dev(1,11), 'dev/null':char_dev(1,3)})
    load = ''.join(n+'\n' for n,_ in modules).encode()
    entries['lib/modules/modules.load'] = entry(0o100444,load)
    for n,payload in modules: entries['lib/modules/'+n] = entry(0o100444,payload)
    entries['TRAILER!!!'] = entry(0)
    ram = gzip.compress(write_cpio(entries),compresslevel=5,mtime=0)
    _,_,overlay = dt_entry(dtbo); orig = parts['dtb']; ep,off,_ = dt_entry(orig)
    base = (BOARD/'out-cannon/cannon.dtb').read_bytes()
    with tempfile.TemporaryDirectory() as tmp:
        folder=Path(tmp); b=folder/'base.dtb'; o=folder/'overlay.dtbo'; m=folder/'merged.dtb'; b.write_bytes(base);o.write_bytes(overlay)
        tokens=output('fdtget','-t','s',b,'/chosen','bootargs').split()
        # 诊断程序不进入 Android；不向原版内核传入仅存在于旧调试内核的参数。
        args=[x for x in tokens if not x.startswith(('cannon.','mtk_wdt.cannon_','rdinit=','init='))]
        subprocess.run(['fdtput','-t','s',b,'/chosen','bootargs',' '.join(args)],check=True)
        subprocess.run(['fdtoverlay','-i',b,'-o',m,o],check=True)
        require(output('fdtget','-t','s',m,'/mtu3_0@11200000','dr_mode')=='peripheral','合并后不再是 USB 外设模式')
        require('xiaomi,cannon-mtu3' in output('fdtget','-t','s',m,'/mtu3_0@11200000','compatible').split(),'MTU3 绑定丢失')
        dt=b.read_bytes(); merged=sha(m.read_bytes())
    table=bytearray(orig[:off]); struct.pack_into('>I',table,4,off+len(dt)); struct.pack_into('>I',table,ep,len(dt));table.extend(dt)
    require(dt_entry(table)[2]==dt,'DT 表回读失败')
    page=info['page_size']; hdr=bytearray(stock[:page]); require(not any(t.startswith(('rdinit=','init=')) for t in info['cmdline'].split()),'底包已改过 init')
    cmd=(info['cmdline']+' rdinit=/init').strip().encode();require(len(cmd)<512,'头部命令行溢出');hdr[64:576]=cmd.ljust(512,b'\0');hdr[608:1632]=bytes(1024)
    for idx,val in [(8,len(kernel)),(16,len(ram)),(1648,len(table))]:struct.pack_into('<I',hdr,idx,val)
    digest=hashlib.sha1()
    for data in (kernel,ram,b'',b'',table):digest.update(data);digest.update(struct.pack('<I',len(data)))
    hdr[576:608]=digest.digest()+bytes(12); image=bytearray(hdr)
    for part in (kernel,ram,table):image.extend(part);image.extend(bytes(-len(image)%page))
    require(len(image)<=len(stock),'镜像超过 boot 分区')
    check,p=boot_parts(image); require(p['kernel']==kernel and p['dtb']==table and check['cmdline']==cmd.decode(),'成品内核、头部或 DT 槽不匹配'); actual=read_cpio(gzip.decompress(p['ramdisk']))
    require(set(actual)==set(entries)-{'TRAILER!!!'},'ramdisk 含未预期内容'); require(all(actual[n][1]==entries[n][1] and actual[n][0][1:6]==entries[n][0][1:6] and actual[n][0][9:11]==entries[n][0][9:11] for n in actual),'ramdisk 回读不一致')
    report=dict(status='host-verified-phone-diagnostic-not-android',boot_template_sha256=BOOT,unchanged_dtbo_sha256=DTBO,kernel_release=RELEASE,kernel_sha256=IMAGE,init_sha256=sha(elf),merged_dtb_sha256=merged,boot_bytes=len(image),boot_sha256=sha(image),modules=ledger)
    dest.parent.mkdir(parents=True,exist_ok=True)
    with dest.open('xb') as f:f.write(image)
    with dest.with_suffix('.json').open('x') as f:json.dump(report,f,indent=2);f.write('\n')
    print('已回读核实诊断镜像：',dest,'字节',len(image),'目标模块',len(modules),'SHA256',sha(image))

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--init',type=Path,default=HERE/'stage1-init/init');ap.add_argument('--io',type=Path,default=HERE/'io/build-a/modules');ap.add_argument('--empty',action='store_true');ap.add_argument('dest',type=Path); argv=ap.parse_args();build(argv.init,argv.io,argv.empty,argv.dest)
