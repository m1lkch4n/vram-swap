// poc16.c - FINAL WORKING: fb desc at +0x4220 (16-byte aligned!),
//           0x1708 = 0x80000422, VA window 1GB..2GB (PDE[2],[3]=PT|0x03)
// VICTORY CRITERION: BAR1 reads == pass-through VRAM reads at same offsets
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>

#define VRAM_BASE 0x02000000UL
#define PT_OFF    0x10000
#define NPTE      (256UL * 1024)

static volatile uint8_t *bar0, *bar1;
static uint32_t rd(int o){ return *(volatile uint32_t*)(bar0+o); }
static void wr(int o, uint32_t v){ *(volatile uint32_t*)(bar0+o) = v; }
#define LOG(...) do { printf(__VA_ARGS__); fflush(stdout); sync(); } while(0)

static void drain(void) {
    volatile uint8_t *p;
    for (p = bar1 + VRAM_BASE; p < bar1 + VRAM_BASE + 0x8000; p += 4096) (void)*p;
    for (p = bar1 + VRAM_BASE + PT_OFF; p < bar1 + VRAM_BASE + PT_OFF + (2UL<<20); p += 4096) (void)*p;
}

static int flush_100c80(uint32_t id) {
    int i;
    wr(0x100c80, (id << 16) | 1);
    for (i = 0; i < 20000; i++) if (!(rd(0x100c80) & 1)) return 0;
    LOG("  flush %x timeout: %08x\n", id, rd(0x100c80));
    return -1;
}

static int flush_070000(void) {
    int i;
    wr(0x070000, 1);
    for (i = 0; i < 5000; i++) if (!(rd(0x070000) & 2)) return 0;
    LOG("  070000 timeout: %08x\n", rd(0x070000));
    return -1;
}

static void vm_disable(void) {
    wr(0x1708, 0); wr(0x170c, 0); wr(0x1704, 0);
    flush_070000();
}

static void report_faults(void) {
    uint32_t idx = rd(0x100c90);
    LOG("0x100c90 = %08x\n", idx);
    if (!(idx & 0x80000000)) { LOG("no fault pending\n"); return; }
    if (idx == 0xffffffff) { LOG("PFB DEAD\n"); return; }
    idx &= 0x00ffffff;
    for (int slot = 0; slot < 4; slot++) {
        uint32_t trap[6];
        uint32_t cur = rd(0x100c90);
        if (!(cur & 0x80000000)) break;
        uint32_t i = cur & 0x00ffffff;
        for (int j = 0; j < 6; j++) {
            wr(0x100c90, i | ((uint32_t)j << 24));
            trap[j] = rd(0x100c94);
        }
        LOG("fault#%u: t=[%08x %08x %08x %08x %08x %08x]\n",
            i, trap[0], trap[1], trap[2], trap[3], trap[4], trap[5]);
        LOG("  engine=%02x reason=%02x client=%02x sub=%02x VA=%02x%04x%04x rw=%s\n",
            trap[0] & 0xff, (trap[0] >> 8) & 0xff, (trap[0] >> 16) & 0xff,
            (trap[0] >> 24) & 0xff, trap[5] & 0xff, trap[4] & 0xffff, trap[3] & 0xffff,
            (trap[5] & 0x100) ? "READ" : "WRITE");
        wr(0x100c90, i | 0x80000000);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int f0 = open("/sys/bus/pci/devices/0000:01:00.0/resource0", O_RDWR|O_SYNC);
    int f1 = open("/sys/bus/pci/devices/0000:01:00.0/resource1_wc", O_RDWR|O_SYNC);
    if (f0<0||f1<0){ perror("open"); return 1; }
    bar0 = mmap(NULL,16UL<<20,PROT_READ|PROT_WRITE,MAP_SHARED,f0,0);
    bar1 = mmap(NULL,256UL<<20,PROT_READ|PROT_WRITE,MAP_SHARED,f1,0);
    if (bar0==MAP_FAILED||bar1==MAP_FAILED){ perror("mmap"); return 1; }
    LOG("mapped ok\n");

    uint32_t pramin0 = rd(0x1700);
    wr(0x100c90, 0x000d0fff);
    report_faults();
    vm_disable();

    /* reference reads in PASS-THROUGH mode (VA==VRAM) */
    LOG("REF VRAM[0]        = %08x\n", *(volatile uint32_t*)(bar1+0));
    LOG("REF VRAM[0x1000]   = %08x\n", *(volatile uint32_t*)(bar1+0x1000));
    LOG("REF VRAM[0x76000]  = %08x\n", *(volatile uint32_t*)(bar1+0x76000));
    LOG("REF VRAM[base]     = %08x\n", *(volatile uint32_t*)(bar1+VRAM_BASE));
    LOG("REF VRAM[base+0x210]= %08x\n", *(volatile uint32_t*)(bar1+VRAM_BASE+0x210));

    /* clean instance area */
    for (uint32_t o = 0; o < 0x21000; o += 8)
        *(volatile uint64_t*)(bar1 + VRAM_BASE + o) = 0;

    /* VM page directory at +0x200; PDE[2],PDE[3] = VA 1GB..2GB */
    volatile uint64_t *pgd = (volatile uint64_t*)(bar1 + VRAM_BASE + 0x200);
    pgd[2] = (uint64_t)(VRAM_BASE + PT_OFF) | 0x03;
    pgd[3] = (uint64_t)(VRAM_BASE + PT_OFF) | 0x03;

    /* page tables: PTE = VRAM addr | 1 */
    volatile uint64_t *pt = (volatile uint64_t*)(bar1 + VRAM_BASE + PT_OFF);
    for (uint32_t i = 0; i < NPTE; i++) pt[i] = ((uint64_t)i << 12) | 1;
    drain();
    LOG("PGD+PT built\n");

    /* dma objects: pramin_bar @+0x4200 (16-aligned), fb_bar @+0x4220 (16-aligned) */
    volatile uint32_t *pramin_desc = (volatile uint32_t*)(bar1 + VRAM_BASE + 0x4200);
    pramin_desc[0] = 0x7fc00000;
    pramin_desc[1] = 0x000fffff;
    pramin_desc[2] = 0x00000000;
    pramin_desc[3] = 0x00000000;
    pramin_desc[5] = 0x00000000;
    volatile uint32_t *fb_desc = (volatile uint32_t*)(bar1 + VRAM_BASE + 0x4220);
    fb_desc[0] = 0x7fc00000;
    fb_desc[1] = 0x40000000 + 0x10000000 - 1;
    fb_desc[2] = 0x40000000;
    fb_desc[3] = 0x00000000;
    fb_desc[5] = 0x00000000;
    drain();
    LOG("descs written\n");

    wr(0x1700, VRAM_BASE >> 16);
    wr(0x1704, 0x00000000 | (VRAM_BASE >> 12));
    wr(0x1704, 0x40000000 | (VRAM_BASE >> 12));
    wr(0x1710, 0);
    wr(0x170c, 0x00000420);
    wr(0x1708, 0x80000000 | 0x00000422);
    flush_070000();
    flush_100c80(4);
    flush_100c80(6);
    LOG("enabled: 1700=%08x 1704=%08x 1708=%08x 170c=%08x\n",
        rd(0x1700), rd(0x1704), rd(0x1708), rd(0x170c));

    LOG("BAR1[0] = %08x\n", *(volatile uint32_t*)(bar1+0));
    LOG("BAR1[0x1000] = %08x\n", *(volatile uint32_t*)(bar1+0x1000));
    LOG("BAR1[0x76000] = %08x\n", *(volatile uint32_t*)(bar1+0x76000));
    report_faults();

    vm_disable();
    wr(0x1700, pramin0);
    LOG("ALL DONE\n");
    return 0;
}
