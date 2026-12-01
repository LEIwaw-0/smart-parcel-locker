/******************************************************
**  storage.c - 追加式 Flash 记录层（档 2：单扇区 S11）
**
**  契约: study/43-取件码追加式存储契约.md
**  PC 侧等价实现与掉电矩阵: study/labs/append_flash.py
**
**  三条不许改的铁律：
**    1) magic 最后写。NOR 擦除态全 FF，magic 未写 = FFFFFFFF -> 扫描跳过，
**       半截记录永不被采纳。顺序写反等于没做原子提交。
**    2) 扫描必须扫完整个扇区，不许遇到第一个全 FF 槽就停。擦除被掉电打断时
**       前段已是 FF、后段仍有效，提前停会把"丢一条"放大成"全空"。
**    3) 只有整槽 68 字节全 FF 才算空槽。半截槽里已编程的字节不可复用
**       （NOR 只能 1->0），必须跳过废弃，损失 68 字节到下次擦除才回收。
**
**  已知代价：擦除 128KB 扇区期间 CPU 取指停顿，整机冻结约 1 秒
**  （DS8626 Rev 12 Table 40，PSIZE=x32 无 VPP: Typ 1s / Max 2s）。
**  档 2 只有这一个危险窗口；档 3 用 AB 双扇区消灭它。
******************************************************/
#include "storage.h"
#include "delay.h"
#include "stm32f4xx_flash.h"
#include <stdio.h>
#include <string.h>

#define STORAGE_BASE      0x080E0000UL
#define STORAGE_SECTOR    FLASH_Sector_11
#define STORAGE_VOLTAGE   VoltageRange_3
#define STORAGE_MAGIC     0xCFB88126UL     /* 旧格式 0xCFB88125 + 1 */
#define STORAGE_NONE      0xFFFFFFFFUL

static uint32_t s_crc_tab[256];
static uint8_t  s_tab_ready;
static uint8_t  s_valid;
static uint32_t s_seq;
static uint32_t s_best_off;
static uint32_t s_next_off = STORAGE_NONE;
static uint32_t s_erase_count;

/*------------------------------------------------------
 * crc32_init - 生成 zlib CRC32 查表（多项式 0xEDB88320 反射）
 *
 * 上电跑一次 2048 轮移位，几十微秒，换掉 1KB 常量表。
 * **不用 F407 硬件 CRC 外设**：它是 0x04C11DB7 非反射（CRC-32/MPEG-2），
 * 结果与 zlib.crc32 不同，PC 模拟器会对不上（契约 §七 / 挂点 H5）。
 *------------------------------------------------------*/
static void crc32_init(void)
{
    uint32_t i, j, c;
    for (i = 0; i < 256u; i++)
    {
        c = i;
        for (j = 0; j < 8u; j++)
            c = (c & 1u) ? (0xEDB88320UL ^ (c >> 1)) : (c >> 1);
        s_crc_tab[i] = c;
    }
    s_tab_ready = 1;
}

static uint32_t crc32(const uint8_t *p, uint16_t n)
{
    uint32_t c = 0xFFFFFFFFUL;
    while (n--)
        c = s_crc_tab[(c ^ (uint32_t)*p++) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFUL;
}

/*------------------------------------------------------
 * prog_bytes - 逐字节编程，任一次失败立刻返回 0
 *
 * 原 codebox.c 写的是 while(FLASH_ProgramByte(...) != FLASH_COMPLETE);
 * 硬件真出错时死循环（O0 报告 P3）。这里改成失败即返回，让调用方保留
 * RAM 副本下次重试，而不是把整机挂死。
 *------------------------------------------------------*/
static uint8_t prog_bytes(uint32_t addr, const uint8_t *p, uint16_t n)
{
    uint16_t i;
    for (i = 0; i < n; i++)
        if (FLASH_ProgramByte(addr + i, p[i]) != FLASH_COMPLETE)
            return 0;
    return 1;
}

static void flash_open(void)
{
    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                    FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
}

/*------------------------------------------------------
 * Storage_Init - 扫完整个扇区，定位最新有效记录与第一个空槽
 *
 * 三种槽：整槽全 FF = 空槽（记下第一个）；magic 对且 CRC 通过 = 有效
 * （参与 seq 竞争）；其余 = 废弃，继续往后。
 * seq 用有符号差值比较，天然处理 uint32 回绕，成本为零。
 *------------------------------------------------------*/
void Storage_Init(void)
{
    uint32_t off;

    if (!s_tab_ready) crc32_init();

    s_valid    = 0;
    s_seq      = 0;
    s_best_off = 0;
    s_next_off = STORAGE_NONE;

    for (off = 0; off + STORAGE_REC <= STORAGE_SECTOR_BYTES; off += STORAGE_REC)
    {
        const uint8_t *r = (const uint8_t *)(STORAGE_BASE + off);
        uint32_t magic, seq, crc;
        uint16_t k;
        uint8_t  blank = 1;

        for (k = 0; k < STORAGE_REC; k++)
            if (r[k] != 0xFFu) { blank = 0; break; }
        if (blank)
        {
            if (s_next_off == STORAGE_NONE) s_next_off = off;
            continue;                       /* 不 break：后面可能还有有效记录 */
        }

        memcpy(&magic, r + 0, 4);
        if (magic != STORAGE_MAGIC) continue;
        memcpy(&crc, r + 64, 4);
        if (crc32(r, 64) != crc) continue;
        memcpy(&seq, r + 4, 4);
        if (!s_valid || (int32_t)(seq - s_seq) > 0)
        {
            s_valid    = 1;
            s_seq      = seq;
            s_best_off = off;
        }
    }

    printf("[STORAGE] init: valid=%d seq=%lu next_off=%ld slots=%u\r\n",
           (int)s_valid, (unsigned long)s_seq, (long)s_next_off,
           (unsigned)STORAGE_SLOTS);
}

uint8_t Storage_Load(uint8_t *out)
{
    if (!s_valid) return 0;
    memcpy(out, (const void *)(STORAGE_BASE + s_best_off + 8), STORAGE_PAYLOAD);
    return 1;
}

/*------------------------------------------------------
 * Storage_Save - 追加一条记录；写满则先擦扇区（档 2 唯一的危险窗口）
 *
 * 物理写入顺序 seq+payload -> crc -> magic，magic 是提交标记。
 * CRC 覆盖偏移 0..63（含 magic），所以先在 RAM 里算好再落盘。
 * 擦除失败或编程失败都返回 0，RAM 副本由调用方保留，下次写入自然重试。
 *------------------------------------------------------*/
uint8_t Storage_Save(const uint8_t *in)
{
    uint8_t  rec[STORAGE_REC];
    uint32_t magic = STORAGE_MAGIC;
    uint32_t seq   = s_seq + 1u;
    uint32_t crc, base, t0, t1, t2;
    uint32_t cyc_ms = SystemCoreClock / 1000u;
    uint32_t cyc_us = SystemCoreClock / 1000000u;
    uint8_t  ok;

    if (!s_tab_ready) crc32_init();

    memcpy(rec + 0, &magic, 4);
    memcpy(rec + 4, &seq, 4);
    memcpy(rec + 8, in, STORAGE_PAYLOAD);
    crc = crc32(rec, 64);
    memcpy(rec + 64, &crc, 4);

    flash_open();
    t0 = Delay_CycNow();
    t1 = t0;

    if (s_next_off == STORAGE_NONE)
    {
        if (FLASH_EraseSector(STORAGE_SECTOR, STORAGE_VOLTAGE) != FLASH_COMPLETE)
        {
            t1 = Delay_CycNow();
            FLASH_Lock();
            printf("[STORAGE] GC erase FAIL after %lu ms\r\n",
                   (unsigned long)((t1 - t0) / cyc_ms));
            return 0;
        }
        t1 = Delay_CycNow();
        s_erase_count++;
        s_next_off = 0;
        printf("[STORAGE] GC erase=%lu ms (count=%lu)\r\n",
               (unsigned long)((t1 - t0) / cyc_ms),
               (unsigned long)s_erase_count);
    }

    base = STORAGE_BASE + s_next_off;
    ok = prog_bytes(base + 4, rec + 4, 60)      /* seq + payload */
      && prog_bytes(base + 64, rec + 64, 4)     /* crc           */
      && prog_bytes(base + 0, rec + 0, 4);      /* magic 最后写  */
    t2 = Delay_CycNow();
    FLASH_Lock();

    if (!ok)
    {
        printf("[STORAGE] save FAIL at off=%lu\r\n", (unsigned long)s_next_off);
        return 0;
    }

    s_seq      = seq;
    s_valid    = 1;
    s_best_off = s_next_off;
    s_next_off += STORAGE_REC;
    if (s_next_off + STORAGE_REC > STORAGE_SECTOR_BYTES)
        s_next_off = STORAGE_NONE;

    printf("[STORAGE] save seq=%lu off=%lu prog=%lu us erases=%lu\r\n",
           (unsigned long)s_seq, (unsigned long)s_best_off,
           (unsigned long)((t2 - t1) / cyc_us),
           (unsigned long)s_erase_count);
    return 1;
}

uint32_t Storage_Seq(void)        { return s_seq; }
uint32_t Storage_EraseCount(void) { return s_erase_count; }
uint32_t Storage_NextOff(void)    { return s_next_off; }
