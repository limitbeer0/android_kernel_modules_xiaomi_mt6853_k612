# SPDX-License-Identifier: GPL-2.0
obj-m += bt_drv.o
bt_drv-y := stp_chrdev_bt.o
ccflags-y += -DMTK_WCN_WMT_STP_EXP_SYMBOL_ABSTRACT -DWMT_IDC_SUPPORT=0
ccflags-y += -I$(src)/../wmt/common_main/include
ccflags-y += -I$(src)/../wmt/common_main/linux/include -I$(src)/../wmt/debug_utility
ccflags-y += -I$(src)/../../kernel_device_modules-6.12/drivers/misc/mediatek/include/mt-plat
