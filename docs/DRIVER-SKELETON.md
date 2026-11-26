# Скелет драйвера (vm_init / vm_map / vm_remap)

> Статус: исследовательский эскиз, НЕ готовый kernel-модуль и НЕ готовый swap-драйвер.
> Он описывает, что нужно реализовать после проверки VM в PoC16/17, но сам по себе
> не превращает доступ через 256-МБ окно в безопасное 512-МБ swap-устройство.

## Идея

BAR1-апертура PCI физически равна 256 МБ (у GT210/310). Чип же имеет 512 МБ VRAM.
Через внутренний VM GPU (таблицы страниц в VRAM + дескрипторы BAR) окно 256 МБ
показывает произвольную 256-МБ область из 512 МБ. Значит «вид из CPU» = одно окно,
но **адресуемая память = все 512 МБ** (доказано poc.c: метка записана на
VRAM[0x10000000] и прочитана из VRAM[0x1ffff000]).

Чтобы операционная система видела 512-МБ swap-устройство, нужен промежуточный
слой (block device / blk_swtich), который сам переключает окно (PTE-ремап)
по мере обращения к разным 256-МБ половинам.

## Слои решения

| Слой | Роль | Статус |
|------|------|--------|
| VM-рецептура (`docs/GT218-VM-NOTES.md`) | программирование регистров/PTE/дескрипторов | ✅ доказано (poc16/17) |
| Block-device драйвер | экспорт 512-МБ устройства, управление PTE-банкингом | ❌ не реализован, ниже только эскиз |
| Интеграция со swap | `mkswap`/`swapon` поверх устройства | 🟡 тривиально |

## Каркас модуля (linux/block)

```c
// vramswap_blk.c  (эскиз; скомпилируйте против ваших linux-headers)
#include <linux/module.h>
#include <linux/blkdev.h>
#include <linux/hdreg.h>

#define VRAM_TOTAL   (512UL << 20)   /* физический VRAM (из 0x10020c)   */
#define WINDOW_SIZE  (256UL << 20)   /* BAR1-апертура                    */

static struct gendisk *gd;
static struct request_queue *q;
static DEFINE_SPINLOCK(lock);

/* --- VM-уровень: библиотека из PoC16/17 -------------------------------- */
void vram_vm_map(uint64_t vram_off, uint32_t pte_idx);      /* PTE = off|1 + флаши */
void vram_vm_bank(size_t bank);                              /* выбрать 256-МБ банк */
/* реализация — прямой перенос vm_enable()/vm_disable()/flush_100c80(4,6)
   из src/poc17.c, но через ioremap(resource0/resource1). */

static blk_qc_t svr_req(struct request_queue *q, struct bio *bio)
{
    struct bio_vec bvec;
    struct bvec_iter iter;
    size_t pos = bio->bi_iter.bi_sector << 9;
    size_t len = bio->bi_iter.bi_size;

    if (pos + len > VRAM_TOTAL) return BLK_QC_T_NONE; /* out of range */

    bio_for_each_segment(bvec, bio, iter) {
        size_t off = pos + iter.bi_offset;   /* VRAM offset */
        size_t bank = off / WINDOW_SIZE;     /* 0|1 */
        size_t win  = off % WINDOW_SIZE;

        vram_vm_bank(bank);                  /* переключить окно */
        void *addr = ioremap_wc(BAR1_BASE_PA + win, iter.bi_len);
        if (bio_data_dir(bio) == WRITE)
            memcpy_toio(addr, page_address(bvec.bv_page) + bvec.bv_offset,
                        iter.bi_len);
        else
            memcpy_fromio(page_address(bvec.bv_page) + bvec.bv_offset,
                          addr, iter.bi_len);
        iounmap(addr);
        pos += iter.bi_len;
    }
    bio_endio(bio);
    return BLK_QC_T_NONE;
}
```

### Ключевые моменты
- **Банкинг**: обращение к VRAM-адресу ≥ 256 МБ требует сперва
  `vram_vm_bank(bank)` (это PTE-ремап + `flush_100c80(6)`).
- **Выравнивание дескрипторов 16 байт** — обязательное (см. грабли в notes).
- Фолты при невалидном конфиге **могут убить машину** — конфиг обязан быть
  валидным до первого доступа (опыт poc13).
- Для максимальной производительности лучше переключать банк не на каждый
  биосегмент, а кэшировать «текущий банк» и менять только при переходе границы.

### Интеграция
```
make -C /lib/modules/$(uname -r)/build M=$PWD modules
# Это только целевая схема, НЕ выполняйте: готового vramswap_blk.ko пока нет.
# insmod vramswap_blk.ko
# mkswap /dev/vramswap
# swapon -p 90 /dev/vramswap
```

## Почему сразу не дали все 512 МБ через phram?
`phram` (уже используемый для 256 МБ) маппит **физическую** апертуру PCI как есть:
256 МБ, и не более — потому что за 0xefffffff PCI-пространство заканчивается.
Вся «вторая половина» живёт внутри GPU и достаётся только через его VM.
