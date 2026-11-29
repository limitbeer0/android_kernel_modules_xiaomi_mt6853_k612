/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2019 MediaTek Inc.
 *
 * apusys_trace.h / trace_async_tag() are not available in the 6.12 vendor
 * module tree, so the VPU ftrace markers are compiled out.  The call sites in
 * vpu_main.c/vpu_hw.c are kept for a later re-enable.
 */
#ifndef __VPU_TRACE_H__
#define __VPU_TRACE_H__

#define vpu_trace_begin(...)	do { } while (0)
#define vpu_trace_end(...)	do { } while (0)

#endif /* __VPU_TRACE_H__ */
