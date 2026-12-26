# Cannon MT6853 connectivity transport (ACK 6.18)

<!-- cannon-current-20261226 -->
## Current context (2026-12-26)

The test228 probe was an earlier checkpoint. Later WLAN tests restored Gen4m runtime Wi-Fi operation, and test255 confirmed Bluetooth HAL ON/OFF and post-reboot enable over WMT/STP. Keep CONSYS v2 and the matched firmware/modules; current images are header v4, not the old single boot/v3 layout. Full wireless regression is separate. See [WLAN](../ack618/WLAN.md), [Bluetooth](../stpbt/README.md) and [status](../../STATUS.md).
<!-- /cannon-current-20261226 -->

Build against the prepared vendor output with the same LLVM as the vendor modules.
Supply the matching BTIF and mtk_disp_notify Module.symvers via KBUILD_EXTRA_SYMBOLS.

    make -C "$COMMON" O="$OUT" ARCH=arm64 LLVM=1 M="$MODULES/cannon/wmt" \
        DEVICE_MODULES_PATH="$MODULES/kernel_device_modules-6.12" MTK_PLATFORM=mt6853 \
        CONFIG_MTK_BTIF=m CONFIG_MTK_COMBO=y CONFIG_MTK_COMBO_CHIP_CONSYS_6853=y \
        CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH=y KBUILD_EXTRA_SYMBOLS="$SYMVERS" modules

Runtime test on test228 with the matching ack618/dtbo-src overlay:
load btif_drv, emimpu and wmt_drv after mtk_disp_notify. The stock loader
needs Android ueventd firmware fallback for WMT_SOC.cfg on this MIUI build.
Verified probe, loader exit 0 and A-die 0x6631. Boot integration and individual
radio drivers remain separate work.
