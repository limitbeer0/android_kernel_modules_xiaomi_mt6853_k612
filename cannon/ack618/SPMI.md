# Cannon SPMI on ACK 6.18

<!-- cannon-current-20261226 -->
> **Checkpoint context (2026-12-26):** The results below belong to this test or subsystem; do not treat them as current full-image validation. Cannon now uses header v4 with a verified test260 base and an unfinished test261 charging experiment. See [当前项目状态 / current status](../../STATUS.md) and [test261 交接 / handover](TEST261.md).
<!-- /cannon-current-20261226 -->

Build as external modules using the configured vendor output, Android Clang
and the same KERNELRELEASE as the rest of the board modules. Set
DEVICE_MODULES_PATH to the absolute vendor source directory and
KCONFIG_EXT_PREFIX to that directory with a trailing slash. Pass
CONFIG_CANNON_SPMI=m on the make command line with CONFIG_CANNON_BRINGUP=y.

| M relative to DEVICE_MODULES_PATH | Target |
| --- | --- |
| drivers/spmi | spmi-mtk-pmif.ko |
| drivers/mfd | mtk-spmi-pmic.ko |
| drivers/regulator | mt6315-regulator.ko |

Load in modules.spmi.load order. On test222 the controller bound at
10027000.spmi, the MFD read chip ID 0x15 at 0-03 and regulator_summary
listed 3_vbuck1, 3_vbuck3 and 3_vbuck4. The board lacks some optional
PMIF interrupt names. Interrupt handling and modem RF operation remain
unverified. This probe does not set voltage targets.
