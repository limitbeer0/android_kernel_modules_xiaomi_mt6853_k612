# Cannon MT6360 torch

Build the external drivers/misc/mediatek/flashlight directory with
CONFIG_MTK_FLASHLIGHT=m CONFIG_CANNON_TORCH=m. Append modules.test227.load
once to the base list. It includes the test225 modem modules. The original
MIUI init sets system:camera 0660 on /dev/flashlight.

Only FLED1 is used. FLED2 reported low voltage during the board test.
Torch levels cover 25 to 100 mA. High-current camera strobe is unsupported.
The MIUI quick settings toggle was verified on test226 with the two modules
inserted at runtime. Test227 checked registration and permissions at boot.
