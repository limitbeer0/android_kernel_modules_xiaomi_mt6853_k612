#!/bin/bash
# Build standalone cannon_apusys_mdw.ko (native midware 3.0 + APU backend chain).

set -eo pipefail
ROOT=$(cd -- "$(dirname -- "$0")/.." && pwd)
CORE="$ROOT/../android_kernel_xiaomi_mt6853_k612"
VENDOR="$ROOT/kernel_device_modules-6.12"
OUT=$(printenv OUT || printf '%s' "$ROOT/out-cannon")
LLVM_BIN=$(printenv LLVM_BIN || printf '%s' /usr/lib/llvm-13/bin)
EXTRA_SYMVERS="$OUT/cannon-midware-extra.symvers"
# refresh extra symvers excluding apu power itself
# Keep cannon_apu_power symbols (apusys_power_check) for the midware module
cp "$VENDOR/Module.symvers" "$EXTRA_SYMVERS"
export PATH="$LLVM_BIN:$PATH" KCONFIG_EXT_PREFIX="$VENDOR/"
cd "$ROOT"
make -C "$CORE" O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j6 \
    M="$VENDOR/drivers/misc/mediatek/apusys" \
    DEVICE_MODULES_PATH="$VENDOR" MTK_PLATFORM=mt6853 \
    CONFIG_MTK_APUSYS_SUPPORT=m KBUILD_EXTRA_SYMBOLS="$EXTRA_SYMVERS" \
    EXTRA_CFLAGS="-I$VENDOR/include -I$VENDOR/include/uapi -I$VENDOR/include/soc/mediatek -DCONFIG_MTK_APUSYS_SUPPORT_MODULE=1 -DCONFIG_DEVICE_MODULES_MTK_SMI=1" \
    modules 2>&1 | tee "$OUT/build-midware.log"
module="$VENDOR/drivers/misc/mediatek/apusys/cannon_apusys_mdw.o"
if ! grep -qxF -- "$module" "$VENDOR/modules.order"; then
    printf '%s\n' "$module" >> "$VENDOR/modules.order"
fi
echo "BUILD_RC=0"
