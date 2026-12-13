import os,subprocess
from pathlib import Path
g=Path('/home/lei/cannon/gki-6.12.97');m=Path('/home/lei/cannon/K612/modules-gki/kernel_device_modules-6.12');h=m.parent/'gki-ko/ack-helpers'
env=dict(os.environ,PATH='/usr/lib/llvm-19/bin:/usr/bin:/bin',KCONFIG_EXT_PREFIX=str(m)+'/')
cmd=['make','-C',str(g/'common'),'O='+str(g/'out-vendor'),'ARCH=arm64','LLVM=1','LLVM_IAS=1','KERNELRELEASE=6.12.97-android16-7-gfd16b21e2b97-ab17094856-4k','KCFLAGS=-Wno-error','-j8','M='+str(m),'DEVICE_MODULES_PATH='+str(m),'MTK_PLATFORM=mt6853','KBUILD_EXTRA_SYMBOLS='+str(h/'Module.symvers'),'modules']
with open('/home/lei/cannon/cannon-gki/test207/rebuild-tee-r1.log','w') as log:
 rc=subprocess.call(cmd,env=env,stdout=log,stderr=subprocess.STDOUT)
if not rc:
 p=m/'modules.order';s=p.read_text();extra=str(m/'drivers/misc/mediatek/apusys/cannon_apusys_mdw.o')
 if extra not in s.splitlines():p.write_text(s+extra+'\n')
print('Build exit',rc)
raise SystemExit(rc)
