// SPDX-License-Identifier: GPL-2.0-only
/* Set the ISP driver runtime debug mask (no rebuild/flash needed).
 * Usage: isp_dbgset [mask_hex]
 *   0x1    ISP_DBG_INT       interrupt bookkeeping
 *   0x100  ISP_DBG_BUF_CTRL  enqueue/dequeue control
 *   0x200  ISP_DBG_REF_CNT_CTRL
 *   0x2000 ISP_DBG_ION_CTRL  ion/dma-buf import control
 *   0x0    restore quiet default
 */
#define CONFIG_OF 1
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include "camera_isp.h"

int main(int argc, char **argv)
{
	unsigned int mask = 0x2301;
	int fd, ret;

	if (argc > 1)
		mask = (unsigned int)strtoul(argv[1], NULL, 0);

	fd = open("/dev/camera-isp", O_RDWR);
	if (fd < 0) { perror("open /dev/camera-isp"); return 1; }

	ret = ioctl(fd, ISP_DEBUG_FLAG, &mask);
	printf("ISP_DEBUG_FLAG mask=0x%x ret=%d errno=%d\n", mask, ret, errno);
	close(fd);
	return ret ? 1 : 0;
}
