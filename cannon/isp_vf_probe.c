// SPDX-License-Identifier: GPL-2.0-only
/* Deterministic reproduction of the camerahalserver viewfinder sequence:
 * power RAW-A, reset it, then drive CAM_0 viewFinder ON through ISP_VF_LOG.
 * test154 died here in writel(CAM_REG_DBG_SET(ISP_CAM_C_IDX)+0xa0).
 */
#define CONFIG_OF 1
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include "camera_isp.h"

#define CHECK(cond, ...) do { if (!(cond)) { \
	fprintf(stderr, "FAIL: " __VA_ARGS__); fputc('\n', stderr); return 1; } } while (0)

int main(void)
{
	unsigned int pwr[2];
	unsigned long module;
	unsigned int vf[2];
	int fd, ret;

	alarm(20);
	fd = open("/dev/camera-isp", O_RDWR);
	if (fd < 0) { perror("open /dev/camera-isp"); return 1; }
	printf("opened /dev/camera-isp\n");

	/* RAW A is ISP_CAM_A_IDX in the kernel's dev-node enum. */
	pwr[0] = ISP_CAM_A_IDX; pwr[1] = 1;
	ret = ioctl(fd, ISP_POWER_CTRL, pwr);
	printf("POWER A on ret=%d errno=%d\n", ret, errno);

	module = ISP_CAM_A_IDX;
	errno = 0;
	ret = ioctl(fd, ISP_RESET_BY_HWMODULE, &module);
	printf("RESET A ret=%d errno=%d\n", ret, errno);

	/* This is the exact ioctl that faulted at 0xa0 on test154. */
	vf[0] = 1;              /* viewFinder ON */
	vf[1] = ISP_CAM_A_IDX;  /* CAM_0 */
	errno = 0;
	ret = ioctl(fd, ISP_VF_LOG, vf);
	printf("VF_LOG CAM_0 ON ret=%d errno=%d\n", ret, errno);
	CHECK(ret == 0, "VF_LOG viewFinder ON ret=%d errno=%d", ret, errno);

	usleep(200000);
	vf[0] = 0;
	errno = 0;
	ret = ioctl(fd, ISP_VF_LOG, vf);
	printf("VF_LOG CAM_0 OFF ret=%d errno=%d\n", ret, errno);

	pwr[1] = 0;
	ret = ioctl(fd, ISP_POWER_CTRL, pwr);
	printf("POWER A off ret=%d errno=%d\n", ret, errno);

	close(fd);
	puts("PASS: RAW-A viewFinder sequence survived without kernel fault");
	return 0;
}
