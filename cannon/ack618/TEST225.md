# Cannon ACK 6.18.39 modem bring-up

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

Use the MT6315 overlay in dtbo-src and the test221 init. Build the
external module from cannon/rf-power with the same vendor output and
Android Clang as the other board drivers.

    make -C "$COMMON" O="$VENDOR_OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 \
        M="$PWD/cannon/rf-power" modules

Add the ten modules listed in modules.test225.load to the boot ramdisk.
Append that list once to the base modules.load. It includes both the
SPMI and modem lists. Leave CLDMA out on this CCIF + DPMAIF board.

On MT6853 with MT6315, MT6359P VPU supplies VRFDIG. Follow the 4.14
pmic_initial_setting.c MT6853 branch for SRCLKEN1 HW_LP. Only bit 1 of
VPU_OP_CFG is changed. Voltage selectors are untouched. Unload restores
the saved bit. On test223 the enable register changed from 0x8000 to
0x8002 near 53.68 s. Requiring this bit at module init caused test224's
first-stage loader to reboot at 12 s. Check asynchronously for up to
90 s so an inactive SRCLKEN1 does not block Android startup.

The first test225 boot loaded the module at 11.998 s, applied HW_LP
at 54.562 s and reached MD READY at 55.522 s. At 104 s Android boot
was complete and both RIL instances reported MOLY.NR15.R3.TC8.PR5.SP.V4.P77.
Both slots reported ABSENT. Network registration, calls, data and
modem recovery after a reset still need testing.

On the next reboot HW_LP was applied at 54.858 s and MD reached READY
at 55.746 s. Both versions were populated again at 78 s.
