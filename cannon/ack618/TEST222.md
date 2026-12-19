# Cannon test222 modem probe

Use the modem DTBO in dtbo-src and test221 ramdisk loader. Append
modules.modem.load to lib/modules/modules.load in the ramdisk only for
modem tests. Place all six matching modules in lib/modules before packing.
The providers are under drivers/misc/mediatek in ccci_util, ccmni and
eccci respectively. Use CCIF and DPMAIF only (HIF mask 6).

All six modules passed insmod before boot integration. Loading before
Android starts lets ccci_mdinit open ccci_ccb_ctrl and emdlogger see
the device nodes. Late loading can trigger ccci_shm_bm.c:602.

On test222 the state advanced from 2 to 3 at 55.102 s and reached READY
at 56.226 s. At 62.772 s the modem entered exception, reporting
digrf_mipi.c:570 with parameter 0x80. Android finished booting.
Keep this list opt-in until RF startup and sustained service are verified.
