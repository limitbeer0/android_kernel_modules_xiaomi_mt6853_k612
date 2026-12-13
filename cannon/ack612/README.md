# Cannon official ACK 6.12.97 — test211

This branch preserves the working ACK 6.12 driver source checkpoint separately
from cannon-ack6.18. It does not contain the later 6.18 API or battery fixes.

Official kernel release:
`6.12.97-android16-7-gfd16b21e2b97-ab17094856-4k`.
The official Image.gz is unchanged. Board drivers and firmware load from the
boot ramdisk. See provenance.json and test211-boot.json for exact hashes.

## Included

- Working Cannon GED, Mali, DRM, touchscreen, TEE, UFS and camera changes.
- External ACK DRM/IIO helper sources in gki-ko/ack-helpers.
- Legacy userdata fscrypt adapter in gki-ko/fscrypt-legacy.
- Exact tested 6.12 USB/PHY/SPI/watchdog source adaptations in io/.
- Official GKI config, tested external vendor config, module load list and
  static nolibc first-stage module-loader source.
- Novatek firmware and the Mali workaround payload used in the boot ramdisk.

The recorded vendor-module compiler is ClangBuiltLinux 19.1.7. Rebuild modules
against the exact official ACK headers, symbol CRCs and GKI allowlist, keeping
core configuration and compiler hardening compatible. Do not reuse 6.18 modules.

## Validation and limits

test211 passed dependency/provider/CRC/GKI import checks for 118 modules.
GED reached ready state; its metadata and shared-FD lifecycle checks passed.
Legacy fscrypt key/IV hooks were exercised and existing DE data read correctly.
ADB root worked through the Android debug ramdisk mechanism.

In the recorded device test, a runtime switch to permissive preceded
boot_completed=1. The user confirmed actual display, touch and suspend/resume.
Do not infer an unattended Enforcing cold boot or complete hardware coverage
from this checkpoint. See TEST211.md for the original validation limits.
The fscrypt adapter depends on private functions outside the stable KMI.

## Build and packaging reference

workspace-reference/ retains the scripts used with the existing local layout
under /home/lei/cannon, including gki-6.12.97, K612/modules-gki and the original
board tree. These scripts still require prepared official output trees, local
stock boot/DTBO backups, the board DTB and a matching Android debug policy.
They are reference material, not a standalone clean-checkout build system.

Build the ACK helper modules and fscrypt adapter against the official core
output tree. Build vendor modules against the matching vendor configuration,
using the helper Module.symvers. Build the APU middleware separately, as the
reference module list includes it outside the normal top-level traversal.
Package only after checking the resulting module dependencies and imports.

No compiled boot images, modules, toolchains, private policy files, raw device
logs, screenshots or partition backups are committed in this source checkpoint.
KernelSU/Nova boot patching is separate from the tested baseline.
