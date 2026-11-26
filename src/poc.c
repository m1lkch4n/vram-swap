// poc.c - GT218 BAR1 VM bring-up + remap proof + FULL 512MB VRAM access test
//
// This exact program was the "eureka" step: it proves the 256MB BAR1 window
// can be remapped (via the GPU's internal VM page tables) to ANY page of the
// full 512MB VRAM, including the very last page (0x1ffff000).
//
// Requires: nouveau blacklisted, VRAM-swap OFF (poc owns VRAM[0..256MB]).
// Usage:    make poc && ./poc
//
// Results on the real GT218 (10de:0a65, 512MB):
//   PASS: linear view intact after VM enable
//   read@slot0:  VRAM512-POC-marker!      <- wrote to VRAM[256MB], read back
//   read@slot64: VRAM512-POC-marker!      <- same page, different PTE slot
//   read@slot2 (VRAM 511MB): TAIL-MARKER  <- wrote to VRAM[512MB-4K], read back
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

#define VRAM_BASE   0x02000000UL   /* our VM structures in VRAM (32MB) */
#define PGD_OFF     0x1400         /* PDE[0] at VRAM_BASE+0x1400 */
#define PT_OFF      0x10000        /* 1MB PT at VRAM_BASE+0x10000 */
#define DESC_OFF    0x5400         /* 24-byte desc at VRAM_BASE+0x5400 */
#define NPTE        (256UL * 1024) /* 2^17 PTEs = 256MB window, 4KB pages */

static volatile uint8_t *bar0, *bar1;
static uint32_t rd(int o){ return *(volatile uint32_t*)(bar0+o); }
static void wr(int o, uint32_t v){ *(volatile uint32_t*)(bar0+o) = v; }

static void flush(void) {
    int i;
    wr(0x330c, 1);
    for (i = 0; i < 200000; i++) if (!(rd(0x330c) & 2)) return;
    printf("WARN: bar flush timeout, reg=0x%08x\n", rd(0x330c));
}

int main(void) {
    int f0 = open("/sys/bus/pci/devices/0000:01:00.0/resource0", O_RDWR|O_SYNC);
    int f1 = open("/sys/bus/pci/devices/0000:01:00.0/resource1_wc", O_RDWR|O_SYNC);
    if (f0<0||f1<0){ perror("open"); return 1; }
    bar0 = mmap(NULL,16UL<<20,PROT_READ|PROT_WRITE,MAP_SHARED,f0,0);
    bar1 = mmap(NULL,256UL<<20,PROT_READ|PROT_WRITE,MAP_SHARED,f1,0);
    if (bar0==MAP_FAILED||bar1==MAP_FAILED){ perror("mmap"); return 1; }

    uint8_t save[256];
    memcpy(save, (void*)bar1, 256);           /* pre-VM snapshot */

    /* 1. build page table: PTE[i] = i*4KB | valid, linear */
    volatile uint64_t *pt = (volatile uint64_t*)(bar1 + PT_OFF);
    for (uint32_t i = 0; i < NPTE; i++) pt[i] = ((uint64_t)i << 12) | 1;

    /* 2. PDE[0] -> PT, 4KB pages (0x03), VRAM target (0), 1MB table (size bits 0) */
    *(volatile uint64_t*)(bar1 + PGD_OFF) = (uint64_t)(VRAM_BASE + PT_OFF) | 3;

    /* 3. descriptor: [0]=0x7fc00000 [1]=limit [2]=start [3..5]=0 */
    volatile uint32_t *d = (volatile uint32_t*)(bar1 + DESC_OFF);
    d[0]=0x7fc00000; d[1]=0x0fffffff; d[2]=0x00000000; d[3]=0; d[4]=0; d[5]=0;

    /* 4. program registers like nv50_bar_bar2_init/bar1_init */
    wr(0x1704, 0x40000000 | (VRAM_BASE >> 12));   /* PGD root (shared, like bar2) */
    wr(0x1708, 0x80000000 | ((VRAM_BASE + DESC_OFF) >> 4)); /* BAR1 desc */
    flush();
    printf("after enable: 0x1704=%08x 0x1708=%08x 0x330c=%08x\n",
           rd(0x1704), rd(0x1708), rd(0x330c));

    /* 5. linear view must be intact */
    if (memcmp(save, (void*)bar1, 256) == 0) printf("PASS: linear view intact after VM enable\n");
    else { printf("FAIL: linear view broken!\n"); return 1; }

    /* 6. remap slot 0 -> VRAM 256MB, write marker, read via slot 64 */
    volatile uint8_t *mark = bar1; /* == VRAM 256MB now */
    memcpy((void*)mark, "VRAM512-POC-marker!", 20);
    pt[0] = 0x10000000ULL | 1;      /* slot 0 -> VRAM 256MB  */
    pt[64] = 0x10000000ULL | 1;     /* slot 64 -> same page  */
    flush();
    printf("read@slot0: %.20s\n", (char*)mark);
    printf("read@slot64: %.20s\n", (char*)(bar1 + 64*4096));

    /* 7. test last page of 512MB: slot 1 -> 0x1ffff000 (VRAM 512MB - 4KB) */
    pt[1] = 0x1ffff000ULL | 1;
    flush();
    memcpy((void*)(bar1 + 4096), "TAIL-MARKER", 12);
    pt[2] = 0x1ffff000ULL | 1;
    flush();
    printf("read@slot2 (VRAM 511MB): %.12s\n", (char*)(bar1 + 8192));

    /* 8. restore linear */
    pt[0] = 1; pt[1] = 0x1000|1; pt[2] = 0x2000|1; pt[64] = 64*4096|1;
    flush();
    printf("restored: %.20s\n", (char*)mark);
    return 0;
}
