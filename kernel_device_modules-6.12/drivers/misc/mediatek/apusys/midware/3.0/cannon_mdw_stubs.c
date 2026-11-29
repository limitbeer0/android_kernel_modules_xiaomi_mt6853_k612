// SPDX-License-Identifier: GPL-2.0
/* Weak no-op stubs for optional APU backend hooks (legacy handshake path). */
#include <linux/kernel.h>
int __weak mtk_apu_rpmsg_create_rproc_subdev(void) { return 0; }
int __weak mtk_apu_rpmsg_destroy_rproc_subdev(void) { return 0; }
int __weak kicker_ppb_request_power(void) { return 0; }
int __weak apu_regdump(void) { return 0; }
int __weak reviser_vrv_init(void) { return 0; }
int __weak reviser_vrv_uninit(void) { return 0; }
int __weak reviser_print_boundary(void) { return 0; }
int __weak reviser_print_context_ID(void) { return 0; }
int __weak reviser_print_remap_table(void) { return 0; }
int __weak reviser_print_default_iova(void) { return 0; }
