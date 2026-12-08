/******************************************************
**  storage.c - 追加式 Flash 记录层（档 3：AB 双扇区）
**
**  契约: 追加式记录 —— 每条定长、只追加、按序号回放，见 storage.h 顶部的记录布局
**  掉电矩阵: 擦除中掉电 / 追加中掉电 / 回放中掉电，三种都靠魔数+序号兜底
**
**  三条不许改的铁律：
**    1) magic 最后写。NOR 擦除态全 FF，magic 未写 = FFFFFFFF -> 扫描跳过，
**       半截记录永不被采纳。顺序写反等于没做原子提交。
**    2) 扫描必须扫完整个扇区，不许遇到第一个全 FF 槽就停。擦除被掉电打断时
**       前段已是 FF、后段仍有效，提前停会把"丢一条"放大成"全空"。
**    3) 只有整槽 68 字节全 FF 才算空槽。半截槽里已编程的字节不可复用
**       （NOR 只能 1->0），必须跳过废弃，损失 68 字节到下次擦除才回收。
**
**  档 3 相对档 2 的唯一变化：写满时擦的是**另一个**扇区，而不是自己。
**  擦除期间当前活动扇区仍然满且有效，所以任何掉电点都能读回完整旧版本
**  ——擦除窗口被消灭（PC 掉电矩阵已验，见契约 §13.4）。
**  擦除本身仍冻结整机约 1 秒（DS8626 Rev 12 Table 40，PSIZE=x32 无 VPP:
**  Typ 1s / Max 2s），冻结不可消除，可消除的是"冻结期间无有效数据"。
**
**  B 扇区 S10 @0x080C0000 已于 2026-11-30 实测可擦写（契约 S5）。
******************************************************/
#include "storage.h"
#include "delay.h"
#include "stm32f4xx_flash.h"
#include <stdio.h>
#include <string.h>

#define STORAGE_VOLTAGE   VoltageRange_3
#define STORAGE_MAGIC     0xCFB88126UL     /* 旧格式 0xCFB88125 + 1 */
#define STORAGE_NONE      0xFFFFFFFFUL

typedef struct {
    uint32_t base;
    uint16_t sector;
} storage_bank_t;

static const storage_bank_t s_bank[2] = {
    { 0x080E0000UL, FLASH_Sector_11 },   /* A */
    { 0x080C0000UL, FLASH_Sector_10 },   /* B */
};

static uint32_t s_crc_tab[256];
static uint8_t  s_tab_ready;
static uint8_t  s_valid;
static uint8_t  s_active;                  /* 0 = A, 1 = B */
static uint32_t s_seq;
static uint32_t s_best_off;                /* 活动扇区内最新有效记录的偏移 */
static uint32_t s_next_off = STORAGE_NONE; /* 活动扇区内下一个空槽 */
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
    while (n--) c = s_crc_tab[(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFUL;
}

/*------------------------------------------------------
 * prog_bytes - 逐字节编程，任一字节失败立刻返回 0
 *
 * 用 FLASH_ProgramByte 而不是 Word：载荷 56 字节里手机号/取件码是 ASCII，
 * 按字节写最直观，也避免"长度不是 4 的倍数"的边界处理。
 *------------------------------------------------------*/
static uint8_t prog_bytes(uint32_t addr, const uint8_t *p, uint16_t n)
{
    uint16_t i;
    for (i = 0; i < n; i++)
        if (FLASH_ProgramByte(addr + i, p[i]) != FLASH_COMPLETE) return 0;
    return 1;
}

static void flash_open(void)
{
    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                    FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
}

/*------------------------------------------------------
 * scan_bank - 扫一个扇区的 1927 个槽（上电调，每个扇区各一次）
 *
 * 三种槽：
 *   整槽 68 字节全 FF        -> 空槽，记下第一个（*next_off），继续扫
 *   magic 对 && CRC 通过     -> 有效，参与全局 seq 竞争
 *   其余                     -> 废弃（半截写入 / 擦除残留），跳过
 *
 * seq 用有符号差值比较，天然处理 uint32 回绕：写满 42 亿条也不会选错。
 * 谁赢谁就是活动扇区（s_active / s_best_off 一起更新）。
 *------------------------------------------------------*/
static void scan_bank(uint8_t b, uint32_t *next_off)
{
    uint32_t off;

    for (off = 0; off + STORAGE_REC <= STORAGE_SECTOR_BYTES; off += STORAGE_REC)
    {
        const uint8_t *r = (const uint8_t *)(s_bank[b].base + off);
        uint32_t magic, seq, crc;
        uint16_t k;
        uint8_t  blank = 1;

        for (k = 0; k < STORAGE_REC; k++)
            if (r[k] != 0xFFu) { blank = 0; break; }
        if (blank)
        {
            if (*next_off == STORAGE_NONE) *next_off = off;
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
            s_active   = b;
        }
    }
}

/*------------------------------------------------------
 * Storage_Init - 上电扫描两个扇区，定位最新有效记录与活动扇区
 *
 * 两个扇区都无有效记录（首次上电 / 全新芯片）时活动扇区取 A，
 * 空槽取 A 的第一个全 FF 槽：若 A 偏移 0 还留着旧格式镜像（codebox.c 的
 * legacy 迁移），那个槽不是全 FF，所以 next_off 会是 68 而不是 0。
 *------------------------------------------------------*/
void Storage_Init(void)
{
    uint32_t next_off[2];
    uint8_t  b;

    if (!s_tab_ready) crc32_init();

    s_valid    = 0;
    s_seq      = 0;
    s_best_off = 0;
    s_active   = 0;

    for (b = 0; b < 2u; b++)
    {
        next_off[b] = STORAGE_NONE;
        scan_bank(b, &next_off[b]);
    }
    if (!s_valid) s_active = 0;
    s_next_off = next_off[s_active];

    printf("[STORAGE] scan: A(S11) next=%ld  B(S10) next=%ld\r\n",
           (long)next_off[0], (long)next_off[1]);
    printf("[STORAGE] init: valid=%d seq=%lu bank=%c next_off=%ld slots=%u\r\n",
           (int)s_valid, (unsigned long)s_seq, s_active ? 'B' : 'A',
           (long)s_next_off, (unsigned)STORAGE_SLOTS);
}

uint8_t Storage_Load(uint8_t *out)
{
    if (!s_valid) return 0;
    memcpy(out, (const void *)(s_bank[s_active].base + s_best_off + 8),
           STORAGE_PAYLOAD);
    return 1;
}

/*------------------------------------------------------
 * Storage_Save - 追加一条记录；写满则擦**另一个**扇区并切过去
 *
 * 物理写入顺序 seq+payload -> crc -> magic，magic 是提交标记。
 * CRC 覆盖偏移 0..63（含 magic），所以先在 RAM 里算好再落盘。
 *
 * GC 三步的顺序不可换：先擦对方 -> 擦成功才改 s_active/s_next_off ->
 * 再写新记录。擦除失败直接返回 0，状态一个字节都不动，下次写入自然重试
 * （幂等）。此刻活动扇区仍然满且有效，掉电也读得回完整旧版本。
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
        uint8_t other = (uint8_t)(1u - s_active);
        if (FLASH_EraseSector(s_bank[other].sector, STORAGE_VOLTAGE) != FLASH_COMPLETE)
        {
            t1 = Delay_CycNow();
            FLASH_Lock();
            printf("[STORAGE] GC erase %c FAIL after %lu ms (active stays %c)\r\n",
                   other ? 'B' : 'A',
                   (unsigned long)((t1 - t0) / cyc_ms),
                   s_active ? 'B' : 'A');
            return 0;
        }
        t1 = Delay_CycNow();
        s_erase_count++;
        s_active   = other;
        s_next_off = 0;
        printf("[STORAGE] GC erase %c=%lu ms -> active %c (count=%lu)\r\n",
               other ? 'B' : 'A',
               (unsigned long)((t1 - t0) / cyc_ms),
               other ? 'B' : 'A',
               (unsigned long)s_erase_count);
    }

    base = s_bank[s_active].base + s_next_off;
    ok = prog_bytes(base + 4, rec + 4, 60)      /* seq + payload */
      && prog_bytes(base + 64, rec + 64, 4)     /* crc           */
      && prog_bytes(base + 0, rec + 0, 4);      /* magic 最后写  */
    t2 = Delay_CycNow();
    FLASH_Lock();

    if (!ok)
    {
        printf("[STORAGE] save FAIL bank=%c off=%lu\r\n",
               s_active ? 'B' : 'A', (unsigned long)s_next_off);
        return 0;
    }

    s_seq      = seq;
    s_valid    = 1;
    s_best_off = s_next_off;
    s_next_off += STORAGE_REC;
    if (s_next_off + STORAGE_REC > STORAGE_SECTOR_BYTES)
        s_next_off = STORAGE_NONE;

    printf("[STORAGE] save seq=%lu bank=%c off=%lu prog=%lu us erases=%lu\r\n",
           (unsigned long)s_seq, s_active ? 'B' : 'A',
           (unsigned long)s_best_off,
           (unsigned long)((t2 - t1) / cyc_us),
           (unsigned long)s_erase_count);
    return 1;
}

uint32_t Storage_Seq(void)          { return s_seq; }
uint32_t Storage_EraseCount(void)   { return s_erase_count; }
uint32_t Storage_NextOff(void)      { return s_next_off; }
uint8_t  Storage_ActiveSector(void) { return s_active; }
