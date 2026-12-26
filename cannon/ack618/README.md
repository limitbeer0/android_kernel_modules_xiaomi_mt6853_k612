# Cannon ACK 6.18.39: test218 checkpoint

<!-- cannon-current-20261226 -->
## Current baseline (2026-12-26)

test218 below is the first successful milestone, not the current installation. The release, official Image and pinned Android Clang r596125 remain the same. Starting at test256 the verified layout uses header v4: boot contains the unchanged kernel with no ramdisk; vendor_boot contains both the generic and vendor ramdisks, including existing KernelSU, modules and firmware; no separate init_boot. Keep the paired independent DTBO. The vendor tree name remains kernel_device_modules-6.12.

Local build layout: `/home/lei/cannon/gki-6.18.39/{common,out,out-vendor,toolchain/clang-r596125,publish}`; preserve the official release/KMI, configuration and symbol CRC checks. The published source base is `b54f110` on `cannon-ack6.18`. test260 is the latest verified full vendor_boot; test261 uses its base with an experimental 9 V/2 A DTBO and temporarily loaded candidate modules, not yet a release. For exact test status and artifact provenance see [TEST261.md](TEST261.md) and [repository status](../../STATUS.md). The old 118-module single-boot manifest is historical. Read [TCPM](../tcpc/README.md), [BC1.2/PD](../bc12/README.md) and [MIUI charging](../micharge/README.md) for charging components. Do not infer higher current or charge power from successful compilation or a negotiated PDO alone.
<!-- /cannon-current-20261226 -->

This branch contains the vendor source used to boot the unchanged official
Google ACK/GKI 6.18.39 Image on Redmi Note 9 5G (MT6853T). The vendor directory
retains its original kernel_device_modules-6.12 name.

Official release: 6.18.39-android17-6-g17b650a4e41b-ab17093686-4k.
Tag: android17-6.18-2026-12_r1; build 17093686, kernel_aarch64.
Compiler: Android Clang r596125 (22.0.2). Use the exact official generated
headers/configuration, Module.symvers and GKI symbol lists when rebuilding.
See provenance.json, gki.config, vendor.config and test218-boot.json.

## Confirmed on device

- boot_completed=1, SurfaceFlinger and zygote running, SELinux Enforcing.
- User confirmed physical display and touch.
- Native battery algorithm reported 58% with USB charging. Restoring the
  original test218 boot after a separate KernelSU test also booted, at 57%.
- 118 external modules passed dependency, provider, CRC and GKI import checks.
- Modules and firmware reside in the boot ramdisk; Image.gz is unchanged.
- Only boot was flashed; stock DTBO, LK, Recovery and vbmeta were retained.

## Changes

Adapt timers, GPIO/pinctrl, UFS/RPMB, TEE, DMA heaps, DRM/fences, power-supply
fwnodes, ASoC links, CPU frequency attributes, namespaces and external Kbuild
paths to 6.18. Include matching ACK DRM/IIO helpers and upstream IO drivers
with the established Cannon hardware adaptations.

Initialize the IOMMU lock/list before the synchronous 6.18 consumer scan.
Unsupported legacy Cannon multi-larb pseudo clients return ENODEV rather than
aborting the provider registration; real-client validation remains enabled.
Let the cpufreq core own its available-frequency attribute.

When PTIM voltage is unavailable during early probe, use a valid measured
battery ADC voltage with the existing SOC curve. This fixes the erroneous 0%
report and shutdown,battery without overriding the battery percentage.

## Checkpoint contents and build layout

gki-ko contains the external ACK helper and legacy fscrypt adapter sources.
io contains the exact 6.18 IO sources used by the tested build. init.c is the
static nolibc first-stage module-loader source; modules.load is its root list.
The configurations and boot manifest record the tested build, not a promise
that another compiler produces identical binaries.

The Python packer files are workspace reference scripts. They still require
the existing local Cannon board DTB, pinned stock boot/DTBO backups, firmware
directory, matching debug policy and prepared ACK output trees under
/home/lei/cannon. They have not been made into a standalone clean-checkout
build system. Do not treat them as an automatic flashing installer.
Built boot images, toolchains, output trees and private device logs/backups
are not committed in this source checkpoint.

## Remaining validation

Suspend/resume and complete camera, wireless/modem and other hardware
regression tests remain outstanding. Long-term SOC accuracy also needs testing.
The fscrypt adapter uses internal-function kprobes outside the stable KMI
contract; validate its private layouts and semantics for each new ACK build.
KernelSU is not bundled in the verified baseline.
