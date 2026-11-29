#!/bin/bash
# Build the standalone mt6853-cpufreq-port.ko (compile-only PoC).
# Uses an INDEPENDENT O= directory so it never touches lead's out-cannon.

set -eo pipefail
# Resolve BASE explicitly: this script lives at
# kernel_device_modules-6.12/drivers/misc/mediatek/cpufreq_v1/mt6853-port/
VENDOR=/home/lei/cannon/K612/android_kernel_modules_xiaomi_mt6853_k612/kernel_device_modules-6.12
BASE=$(dirname "$VENDOR")
CORE="$BASE/../android_kernel_xiaomi_mt6853_k612"
OUT="$BASE/out-cpufreq-port"
M="$VENDOR/drivers/misc/mediatek/cpufreq_v1/mt6853-port"
LLVM_BIN=/usr/lib/llvm-13/bin
EXTRA_SYMVERS="$OUT/cpufreq-core-expected.symvers"

mkdir -p "$OUT"

# First time only: prepare an independent build tree from a copy of the
# cannon config. CPU_FREQ on so cpufreq core exports its symbols.
if [ ! -f "$OUT/include/generated/asm-offsets.h" ]; then
    cp "$BASE/out-cannon/.config" "$OUT/.config"
    printf 'CONFIG_CPU_FREQ=y\nCONFIG_CPU_FREQ_GOV_PERFORMANCE=y\nCONFIG_PM_OPP=y\n' >> "$OUT/.config"
    ( cd "$BASE"; export PATH="$LLVM_BIN:$PATH" KCONFIG_EXT_PREFIX="$VENDOR/"
      make -C "$CORE" O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 olddefconfig
      make -C "$CORE" O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 modules_prepare )
fi

# Seed the module symvers from the GKI vmlinux symbols built by out-cannon.
[ -f "$OUT/Module.symvers" ] || cp "$BASE/out-cannon/Module.symvers" "$OUT/Module.symvers"

cd "$BASE"
export PATH="$LLVM_BIN:$PATH" KCONFIG_EXT_PREFIX="$VENDOR/"
make -C "$CORE" O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j6 \
    M="$M" DEVICE_MODULES_PATH="$VENDOR" MTK_PLATFORM=mt6853 \
    KBUILD_EXTRA_SYMBOLS="$EXTRA_SYMVERS" \
    modules 2>&1 | tee "$OUT/build-cpufreq-port.log"

echo "BUILD_RC=0 (.ko: $M/mt6853-cpufreq-port.ko)"
