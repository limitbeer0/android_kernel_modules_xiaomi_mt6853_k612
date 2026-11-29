// SPDX-License-Identifier: GPL-2.0-only
/* Userspace lifecycle test for the legacy APU memory ioctl shim.
 * Build (host): aarch64-linux-gnu-gcc -static -O2 -o apusys_mem_lifecycle
 *   apusys_mem_lifecycle.c
 * Run on device:
 *   /data/local/tmp/apusys_mem_lifecycle
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

/* Copied from 4.14 midware/1.1/apusys_drv.h; do not "fix" the layout. */
struct apusys_mem_ctl { int cmd; };
struct apusys_mem {
    unsigned long long uva;
    unsigned int iova;
    unsigned int size;
    unsigned int iova_size;
    unsigned int align;
    unsigned int cache;
    int mem_type;
    int fd;
    unsigned long long khandle;
    struct apusys_mem_ctl ctl_data;
};
struct hs_begin {
    unsigned long long dev_support;
    unsigned int dev_type_max;
    unsigned int mem_support;
    unsigned int vlm_start;
    unsigned int vlm_size;
};
struct hs_query_dev { unsigned int type; unsigned int num; };
struct apusys_ioctl_hs {
    unsigned long long magic_num;
    unsigned char cmd_version;
    int type;
    union { struct hs_begin begin; struct hs_query_dev dev; };
};

#define APUSYS_MAGIC 'A'
#define APUSYS_IOCTL_HANDSHAKE _IOWR(APUSYS_MAGIC, 0, struct apusys_ioctl_hs)
#define APUSYS_IOCTL_MEM_FREE _IOWR(APUSYS_MAGIC, 2, struct apusys_mem)
#define APUSYS_IOCTL_MEM_IMPORT _IOWR(APUSYS_MAGIC, 3, struct apusys_mem)
#define APUSYS_IOCTL_MEM_UNIMPORT _IOWR(APUSYS_MAGIC, 4, struct apusys_mem)
#define APUSYS_IOCTL_MEM_MAP _IOWR(APUSYS_MAGIC, 15, struct apusys_mem)
#define APUSYS_IOCTL_MEM_UNMAP _IOWR(APUSYS_MAGIC, 16, struct apusys_mem)

#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL: " __VA_ARGS__); fprintf(stderr, "\n"); return 1; } } while (0)

static int abi_check(void)
{
    CHECK(sizeof(struct apusys_mem) == 56, "apusys_mem size=%zu", sizeof(struct apusys_mem));
    CHECK(offsetof(struct apusys_mem, uva) == 0, "uva offset");
    CHECK(offsetof(struct apusys_mem, iova) == 8, "iova offset");
    CHECK(offsetof(struct apusys_mem, size) == 12, "size offset");
    CHECK(offsetof(struct apusys_mem, iova_size) == 16, "iova_size offset");
    CHECK(offsetof(struct apusys_mem, mem_type) == 28, "mem_type offset");
    CHECK(offsetof(struct apusys_mem, fd) == 32, "fd offset");
    CHECK(offsetof(struct apusys_mem, khandle) == 40, "khandle offset");
    CHECK(sizeof(struct apusys_ioctl_hs) == 40, "hs size=%zu", sizeof(struct apusys_ioctl_hs));
    CHECK(offsetof(struct apusys_ioctl_hs, cmd_version) == 8, "cmd_version offset");
    CHECK(offsetof(struct apusys_ioctl_hs, type) == 12, "hs type offset");
    CHECK(_IOC_NR(APUSYS_IOCTL_MEM_FREE) == 2, "nr2 must be MEM_FREE");
    CHECK(_IOC_NR(APUSYS_IOCTL_MEM_IMPORT) == 3, "nr3 must be MEM_IMPORT");
    CHECK(_IOC_NR(APUSYS_IOCTL_MEM_UNIMPORT) == 4, "nr4 must be MEM_UNIMPORT");
    CHECK(_IOC_NR(APUSYS_IOCTL_MEM_MAP) == 15, "nr15 must be MEM_MAP");
    CHECK(_IOC_NR(APUSYS_IOCTL_MEM_UNMAP) == 16, "nr16 must be MEM_UNMAP");
    return 0;
}

static const char *heap_path = "/dev/dma_heap/system";

static int alloc_dmabuf(size_t len)
{
    int heap = open(heap_path, O_RDONLY | O_CLOEXEC);
    struct dma_heap_allocation_data hd = {0};

    if (heap < 0) { perror("open dma_heap"); return -1; }
    hd.len = len;
    hd.fd_flags = O_RDWR | O_CLOEXEC;
    if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &hd) < 0) {
        perror("DMA_HEAP_IOCTL_ALLOC"); close(heap); return -1;
    }
    close(heap);
    return hd.fd;
}

int main(int argc, char **argv)
{
    int apu, fd = -1, fd2 = -1, ret;

    if (argc > 1) heap_path = argv[1];
    printf("heap=%s\n", heap_path);
    if (abi_check())
        return 1;
    printf("ABI OK: apusys_mem=56 hs=40 nr2=FREE nr3=IMPORT nr4=UNIMPORT nr15=MAP nr16=UNMAP\n");

    apu = open("/dev/apusys", O_RDWR | O_CLOEXEC);
    if (apu < 0) { perror("open /dev/apusys"); return 1; }

    /* Handshake BEGIN: the query-dev path is hs.type=2, not nr2. */
    struct apusys_ioctl_hs hs;
    memset(&hs, 0, sizeof(hs));
    hs.type = 1;
    ret = ioctl(apu, APUSYS_IOCTL_HANDSHAKE, &hs);
    CHECK(ret == 0, "handshake begin ret=%d errno=%d", ret, errno);
    printf("handshake magic=%llx ver=%u dev=%llx mem=%x\n",
           hs.magic_num, hs.cmd_version, hs.begin.dev_support, hs.begin.mem_support);

    memset(&hs, 0, sizeof(hs));
    hs.type = 2;
    hs.dev.type = 1;
    ret = ioctl(apu, APUSYS_IOCTL_HANDSHAKE, &hs);
    CHECK(ret == 0, "handshake query-dev ret=%d errno=%d", ret, errno);
    printf("query dev type=1 num=%u\n", hs.dev.num);

    /* nr2 must be MEM_FREE and must not be interpreted as QUERY_DEV. */
    struct apusys_mem bad;
    memset(&bad, 0, sizeof(bad));
    bad.fd = -1;
    errno = 0;
    ret = ioctl(apu, APUSYS_IOCTL_MEM_FREE, &bad);
    CHECK(ret < 0, "MEM_FREE unexpectedly succeeded");
    printf("MEM_FREE with invalid fd: ret=%d errno=%d (expected -EOPNOTSUPP/-EINVAL)\n", ret, errno);

    /* invalid fd and zero size must be rejected before any map is made. */
    bad.fd = -1; bad.size = 4096;
    errno = 0;
    CHECK(ioctl(apu, APUSYS_IOCTL_MEM_MAP, &bad) < 0, "MAP accepted invalid fd");
    bad.fd = 0; bad.size = 0;
    errno = 0;
    CHECK(ioctl(apu, APUSYS_IOCTL_MEM_MAP, &bad) < 0, "MAP accepted zero size");

    fd = alloc_dmabuf(4096);
    CHECK(fd >= 0, "alloc dmabuf failed");

    struct apusys_mem um;
    memset(&um, 0, sizeof(um));
    um.fd = fd; um.size = 4096; um.align = 4096; um.mem_type = 0;
    ret = ioctl(apu, APUSYS_IOCTL_MEM_MAP, &um);
    CHECK(ret == 0, "MAP failed ret=%d errno=%d", ret, errno);
    {
        CHECK(um.iova != 0, "MAP success with iova=0");
        CHECK(um.khandle == 0, "kernel handle leaked to userspace");
        printf("MAP fd=%d iova=%x iova_size=%x\n", fd, um.iova, um.iova_size);

        int other = open("/dev/apusys", O_RDWR | O_CLOEXEC);
        CHECK(other >= 0, "open second session");
        errno = 0;
        CHECK(ioctl(other, APUSYS_IOCTL_MEM_UNMAP, &um) < 0 && errno == ENOENT,
              "cross-session UNMAP was not rejected errno=%d", errno);
        close(other);
        printf("cross-session UNMAP rejected\n");

        /* Explicit unmap with wrong address and wrong size must fail. */
        struct apusys_mem wrong = um;
        wrong.iova += 1;
        errno = 0;
        CHECK(ioctl(apu, APUSYS_IOCTL_MEM_UNMAP, &wrong) < 0, "UNMAP accepted wrong iova");
        wrong = um;
        wrong.iova_size = um.iova_size + 1;
        errno = 0;
        CHECK(ioctl(apu, APUSYS_IOCTL_MEM_UNMAP, &wrong) < 0, "UNMAP accepted oversized range");

        ret = ioctl(apu, APUSYS_IOCTL_MEM_UNMAP, &um);
        CHECK(ret == 0, "explicit UNMAP ret=%d errno=%d", ret, errno);
        errno = 0;
        CHECK(ioctl(apu, APUSYS_IOCTL_MEM_UNMAP, &um) < 0, "double UNMAP unexpectedly succeeded");
        printf("explicit UNMAP OK; double UNMAP rejected\n");
    }

    struct apusys_mem *ro = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(ro != MAP_FAILED, "mmap copyout test page");
    memset(ro, 0, sizeof(*ro)); ro->fd = fd; ro->size = 4096;
    CHECK(mprotect(ro, 4096, PROT_READ) == 0, "mprotect copyout page");
    errno = 0;
    CHECK(ioctl(apu, APUSYS_IOCTL_MEM_MAP, ro) < 0 && errno == EFAULT,
          "MAP copyout rollback errno=%d", errno);
    munmap(ro, 4096);
    printf("MAP copyout failure rolled back (EFAULT)\n");

    memset(&um, 0, sizeof(um)); um.fd = fd; um.size = 8192;
    errno = 0;
    CHECK(ioctl(apu, APUSYS_IOCTL_MEM_MAP, &um) < 0 && errno == ERANGE,
          "MAP oversized buffer errno=%d", errno);
    printf("MAP larger than buffer rejected (ERANGE)\n");

    /* Second map left live on purpose: close(fd/apu) must release the hash entry. */
    fd2 = alloc_dmabuf(8192);
    CHECK(fd2 >= 0, "alloc second dmabuf failed");
    memset(&um, 0, sizeof(um));
    um.fd = fd2; um.size = 8192; um.align = 4096; um.mem_type = 0;
    ret = ioctl(apu, APUSYS_IOCTL_MEM_IMPORT, &um);
    CHECK(ret == 0, "IMPORT failed ret=%d errno=%d", ret, errno);
    printf("IMPORT left live for close-time release iova=%x\n", um.iova);

    if (fd >= 0) close(fd);
    if (fd2 >= 0) close(fd2);
    close(apu);
    printf("PASS: lifecycle test completed (kernel dmesg should show no delayed/unreleased map warning)\n");
    return 0;
}
