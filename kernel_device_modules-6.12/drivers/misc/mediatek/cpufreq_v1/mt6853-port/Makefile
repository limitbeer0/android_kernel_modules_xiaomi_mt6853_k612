# SPDX-License-Identifier: GPL-2.0
# Standalone port target: 4.14 MT6853 MTK cpufreq_v1 -> 6.12
# Kept separate from cpuhvfs/cpufreq-dbg.c and cannon_apusys_mdw.

obj-m += mt6853-cpufreq-port.o

mt6853-cpufreq-port-objs := mt6853_cpufreq_port.o

ccflags-y += -Wno-error
ccflags-y += -I$(src)/../include
ccflags-y += -I$(src)/../../include
