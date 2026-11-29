// SPDX-License-Identifier: GPL-2.0
#ifndef __CANNON_MDW_COMPAT_H__
#define __CANNON_MDW_COMPAT_H__
#include <linux/file.h>
long cannon_mdw_compat_ioctl(struct file *filp, unsigned int cmd, unsigned long arg);
#endif
