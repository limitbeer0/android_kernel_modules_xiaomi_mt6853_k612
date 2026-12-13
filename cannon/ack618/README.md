# Cannon ACK 6.18.39: test218 checkpoint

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
