# Cannon MT6853 connectivity transport (ACK 6.18)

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
