# Cannon MT6360 BC1.2 on ACK 6.18.39 (test257 baseline)

<!-- cannon-current-20261226 -->
## Current policy checkpoint (test260 / test261, 2026-12-26)

The test257 instructions below describe a historical 5 V-only policy. test259/260 supports fixed 9 V PD at 1.5 A with measured-bus and temperature checks, plus the 500 mA host fallback. test259 measured a mean 8.00 W, not 18 W. The test261 local candidate separates input and battery-side current ceilings and reduces the fixed-9 V ramp interval; limits depend on the negotiated contract, board DT, measured battery/charger state and temperature. It was built and loaded at runtime, not validated at the proposed higher power or integrated into vendor_boot. See [test261](../ack618/TEST261.md), [current status](../../STATUS.md) and [TCPM](../tcpc/README.md). The original test257 instructions and results remain below.
<!-- /cannon-current-20261226 -->

For the current PD overlay and limits see [test259](../tcpc/README.md).

Test257 uses the CONSYS v2 DTBO, unchanged test256 boot and an updated
v4 vendor_boot. Build the Cannon T-PHY from cannon/ack618/io and the
MT6360 charger from kernel_device_modules-6.12/drivers/power/supply with
CONFIG_CANNON_BRINGUP=y. Build the policy with the same prepared output
and Android LLVM as the other vendor modules.

    make -C "$COMMON" O="$OUT" ARCH=arm64 LLVM=1 M="$PWD/cannon/bc12" modules
    llvm-strip --strip-debug -o "$DEST/cannon_bc12.ko" cannon/bc12/cannon_bc12.ko

Copy the stripped phy-mtk-tphy.ko and mt6360_charger.ko to DEST as well.
From the modules root run

    python3 cannon/update_vendor_v4.py test256-vendor_boot-v4.img test257-vendor_boot-v4.img \
        "$DEST/phy-mtk-tphy.ko" "$DEST/mt6360_charger.ko" "$DEST/cannon_bc12.ko"

The vendor archive gains one module. The generic gzip member (including
the existing init and KernelSU), kernel and DT table stay unchanged.

MT6360 needs the USB2 analog switch during charger detection. Restore
the data path after classification and on timeout. Only raise limits on
identified DCP/CDP sources in the allowed battery window. Ramp in 200 mA
steps up to 1.5 A. Release on unplug, suspend, shutdown or a failed check.
There is no PD, QC or PPS negotiation. The DT input OVP remains at 6.5 V.

On test257 the wall adapter classified as DCP. In the final 30 s of the
stable interval the MT6360 ADC averaged 4.925 V and 1.332 A. Two earlier
deep suspend events reset the ramp. Reconnecting the host restored SDP,
500 mA limits, and ADB. Long screen-off charging and CDP remain untested.
