# SPDX-License-Identifier: GPL-2.0
#
# VPU 4.0 (MT6853) driver, ported from the 4.14 vendor kernel.
#
# The objects are linked into cannon_apusys_mdw.ko by ../Makefile
# (CANNON_VPU40_OBJS).  There is no standalone ko any more: vpu_main.c
# no longer carries module_init/module_exit, vpu_init()/vpu_exit() are
# invoked from midware/3.0/cannon_mdw_entry.c.
#
# This file is kept so an explicit
#   make M=<this dir>
# still compiles the objects for a quick syntax check.
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/apusys/include/
ccflags-y += -I$(DEVICE_MODULES_PATH)/drivers/misc/mediatek/apusys/power/2.5/inc/
ccflags-y += -I$(DEVICE_MODULES_PATH)/include/
ccflags-y += -I$(src)

obj-m += cannon_vpu40.o
cannon_vpu40-y := vpu_main.o vpu_algo.o vpu_cmd.o vpu_hw.o vpu_mem.o \
		  vpu_power.o vpu_cfg.o
