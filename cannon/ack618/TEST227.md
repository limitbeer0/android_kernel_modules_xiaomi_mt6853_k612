# Cannon MT6360 torch

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

Build the external drivers/misc/mediatek/flashlight directory with
CONFIG_MTK_FLASHLIGHT=m CONFIG_CANNON_TORCH=m. Append modules.test227.load
once to the base list. It includes the test225 modem modules. The original
MIUI init sets system:camera 0660 on /dev/flashlight.

Only FLED1 is used. FLED2 reported low voltage during the board test.
Torch levels cover 25 to 100 mA. High-current camera strobe is unsupported.
The MIUI quick settings toggle was verified on test226 with the two modules
inserted at runtime. Test227 checked registration and permissions at boot.
