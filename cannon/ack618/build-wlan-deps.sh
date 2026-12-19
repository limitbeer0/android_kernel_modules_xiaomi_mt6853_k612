#!/bin/bash
# ACK 17093686. Put clang-r596125/bin on PATH before invoking.
set -euo pipefail
g=$(realpath "${1:?pass the gki-6.18.39 directory}")
out=$(realpath -m "${2:?pass a separate output directory}")
mkdir -p "$out"
cd "$out"
tar xOf "$g/dl/system_dlkm_staging_archive.tar.gz" ./flatten/lib/modules/rfkill.ko > rfkill.ko
echo 'd8f37bd36b24a7f94340b38c34ff4809c5859c6633fed96a756bed950b10f9de  rfkill.ko' | sha256sum -c -
mkdir -p cfg80211
cp "$g"/common/net/wireless/{*.c,*.h,Makefile} cfg80211/
sed -i '/^obj-y += tests/d' cfg80211/Makefile
make -s -j8 -C "$g/common" O="$g/out-vendor" M="$out/cfg80211" ARCH=arm64 LLVM=1 \
  CONFIG_CFG80211=m CONFIG_CFG80211_WEXT=y CONFIG_WEXT_CORE= CONFIG_WEXT_PRIV= CONFIG_WEXT_PROC= \
  KCFLAGS="-DCONFIG_CFG80211_MODULE=1 -DCONFIG_CFG80211_WEXT=1" modules
modinfo -F depends cfg80211/cfg80211.ko | grep -x rfkill
