// nvaregs.c - dump GT218 MMIO registers + BAR1 VM descriptor chain
// usage: ./nvaregs
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

static volatile uint8_t *bar0;
static volatile uint8_t *bar1;

static uint32_t rd(int off) { return *(volatile uint32_t *)(bar0 + off); }

int main(void) {
    int fd = open("/sys/bus/pci/devices/0000:01:00.0/resource0", O_RDWR | O_SYNC);
    if (fd < 0) { perror("resource0"); return 1; }
    bar0 = mmap(NULL, 16 * 1024 * 1024, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (bar0 == MAP_FAILED) { perror("mmap bar0"); return 1; }

    int fd1 = open("/sys/bus/pci/devices/0000:01:00.0/resource1_wc", O_RDWR | O_SYNC);
    if (fd1 < 0) fd1 = open("/sys/bus/pci/devices/0000:01:00.0/resource1", O_RDWR | O_SYNC);
    if (fd1 < 0) { perror("resource1"); return 1; }
    bar1 = mmap(NULL, 256UL * 1024 * 1024, PROT_READ | PROT_WRITE, MAP_SHARED, fd1, 0);
    if (bar1 == MAP_FAILED) { perror("mmap bar1"); return 1; }

    uint32_t vsize = rd(0x10020c);
    uint64_t vram = (vsize & 0x000000ffULL) << 32 | (uint64_t)(vsize & 0xffffff00);
    printf("vram_size_reg 0x10020c = 0x%08x  => VRAM = %llu MiB\n", vsize, (unsigned long long)(vram >> 20));
    printf("strap 0x101000 = 0x%08x\n", rd(0x101000));
    printf("0x1704 (bar2 desc) = 0x%08x\n", rd(0x1704));
    uint32_t r08 = rd(0x1708);
    printf("0x1708 (bar1 desc) = 0x%08x  (enabled=%u, desc_vram_off=0x%llx)\n",
           r08, r08 >> 31, (unsigned long long)((r08 & 0x0fffffff) << 4));
    printf("0x170c (bar2 pgd?) = 0x%08x\n", rd(0x170c));
    printf("0x330c (bar flush) = 0x%08x\n", rd(0x330c));

    // dump BAR1 VM descriptor from VRAM (must be < 256MB to be visible)
    uint64_t doff = (uint64_t)(r08 & 0x0fffffff) << 4;
    if ((r08 >> 31) && doff < (256UL << 20)) {
        volatile uint32_t *d = (volatile uint32_t *)(bar1 + doff);
        printf("BAR1 descriptor @ VRAM 0x%llx:", (unsigned long long)doff);
        for (int i = 0; i < 6; i++) printf(" %08x", *(volatile uint32_t *)((uint8_t *)d + i * 4));
        printf("\n");
    } else {
        printf("BAR1 descriptor not visible in first 256MB (off=0x%llx en=%u)\n",
               (unsigned long long)doff, r08 >> 31);
    }
    return 0;
}
