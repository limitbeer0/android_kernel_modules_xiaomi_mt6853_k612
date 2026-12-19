#!/bin/bash
# Cannon MT6853 on official GKI 17093686. Build WMT and Wi-Fi adaptor first.
set -euo pipefail
g=$(realpath "${1:?pass gki-6.18.39}")
here=$(cd "$(dirname "$0")" && pwd)
v=$(realpath "$here/../kernel_device_modules-6.12")
cfg=$(realpath "${2:?pass cfg80211/Module.symvers}")
disp=$(realpath "${3:?pass mtk_disp_notify Module.symvers}")
export PATH="$g/toolchain/clang-r596125/bin:$PATH"
make -j"${JOBS:-8}" -C "$g/common" O="$g/out-vendor" ARCH=arm64 LLVM=1 \
  M="$here/gen4m" WIFI_IP_SET=3 MTK_ANDROID_WMT=y MTK_ANDROID_EMI=y \
  CONFIG_MTK_EMI=y MODULE_NAME=wlan_drv_gen4m CONFIG_MTK_WIFI_ONLY=m \
  CONFIG_MTK_PLATFORM=mt6853 WLAN_CHIP_ID=6853 MTK_COMBO_CHIP=SOC2_2X2 \
  CONFIG_MTK_COMBO_WIFI_HIF=axi DEVICE_MODULES_PATH="$v" \
  KBUILD_EXTRA_SYMBOLS="$disp $here/wmt/Module.symvers $here/wifi-adaptor/Module.symvers $cfg" \
  KCFLAGS="-ferror-limit=0 -DCONFIG_CFG80211_MODULE=1 -DCONFIG_CFG80211_WEXT=1" modules
