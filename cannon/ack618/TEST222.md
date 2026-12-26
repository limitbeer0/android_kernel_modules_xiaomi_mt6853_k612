# Cannon test222 modem probe

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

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
