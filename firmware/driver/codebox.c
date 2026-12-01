/******************************************************
**  codebox.c - 6-digit pickup code table (Flash-backed)
**
**  See codebox.h for layout. Uses STM32F4 standard peripheral
**  FLASH_Unlock / FLASH_EraseSector / FLASH_ProgramByte / FLASH_Lock.
**  Sector 11 @ 0x080E0000 (128KB). 本板丝印 STM32F407VET6 标称 512KB
**  (末扇区应为 S7 @0x08060000)，但 2026-11-30 实测 S11 可擦写且 S4-S7
**  首字全 FFFFFFFF -> 实际可用 Flash 超出标称值；换真 512KB VE 板会静默失效。
**  证据: study/复盘/2026-11-30_O0-Flash容量测试报告.md
**
**  Code generation: simple xorshift LFSR seeded from the 6 phone digits
**  and box_id. Produces 6 ASCII digits. Not cryptographically secure;
**  adequate for a 4-box parcel locker.
******************************************************/
#include "codebox.h"
#include "delay.h"
#include "stm32f4xx_flash.h"
#include <stdio.h>
#include <string.h>

#define CODEBOX_FLASH_ADDR   0x080E0000UL
#define CODEBOX_SECTOR       FLASH_Sector_11
#define CODEBOX_VOLTAGE      VoltageRange_3

static CodeEntry g_table[CODEBOX_COUNT];

/* ---------- 内部辅助函数 ---------- */

/* xorshift32状态,由手机尾号+box_id播种 */
static uint32_t g_lfsr;

/*------------------------------------------------------
 * lfsr_next - xorshift32 伪随机数发生器（走一步）
 *
 * 状态存放在 g_lfsr 里，三轮移位异或就出下一个数。不用 rand() 是为了
 * 不引入 libc 的随机数模块、也不依赖 srand/系统时间。
 * 注意：lfsr_next 本身确定（同状态同输出），但 gen_code() 的种子里混了
 * Delay_CycNow()（DWT 周期计数），所以同一手机号+同一箱号每次生成的码
 * 都不同，**不可复现**。排查只能靠串口打印的实际码，不能靠重算。
 *------------------------------------------------------*/
static uint32_t lfsr_next(void)
{
    uint32_t x = g_lfsr;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_lfsr = x;
    return x;
}

/* 根据手机尾号+柜格ID生成6位ASCII取件码。phone: 6位ASCII数字。out: 6位ASCII数字+结束符。 */
/*------------------------------------------------------
 * gen_code - 由手机号 + 柜格号生成 6 位数字取件码
 *
 * 种子 = 手机 6 位数字逐位混入（x131）+ 柜格号（x257）+ 当前 DWT 周期数，
 * 然后取 6 次 lfsr_next() % 10，拼成 6 个 ASCII 数字。
 * 必须知道的局限：这是**可预测**的（没有密钥、没有真随机源），只够一个
 * 4 箱快递柜用；真正安全的码来自云端（SET 命令 -> CodeBox_DirectSet）。
 * out 需要 7 字节（6 位数字 + 结尾 0）。
 *------------------------------------------------------*/
static void gen_code(const uint8_t phone[PHONE_LEN], uint8_t box_id,
                     uint8_t out[CODE_LEN + 1])
{
    uint8_t i;
    uint32_t seed = 0x12345678UL;
    for (i = 0; i < PHONE_LEN; i++)
        seed = seed * 131 + (uint32_t)phone[i];
    seed = seed * 257 + (uint32_t)box_id + Delay_CycNow();
    if (seed == 0) seed = 0x55AA55AA;
    g_lfsr = seed;
    for (i = 0; i < CODE_LEN; i++)
        out[i] = (uint8_t)('0' + (lfsr_next() % 10));
    out[CODE_LEN] = 0;
}

/* 将RAM缓存(魔数+表)写入Flash第11扇区。先擦除整个扇区,再逐字节编程。 */
/*------------------------------------------------------
 * flash_flush - 把 RAM 里的码表整体写回 Flash 第 11 扇区
 *
 * 镜像格式：magic(4) + 保留(4) + 码表。流程是"解锁 -> 清错误标志 ->
 * 擦整个扇区 -> 逐字节编程 -> 上锁"。
 * 三个必须知道的代价：
 *   1) 擦扇区时 Flash 总线被占、CPU 取指停顿，整个系统停住（触摸、继电器
 *      看门狗都得等）。停多久：DS8626 Rev 12 Table 40，128KB 扇区、
 *      PSIZE=x32、无 VPP -> Typ 1s / Max 2s。原注释写"几十到上百毫秒"
 *      是错的，已按手册改正；下面用 DWT 实测打印，读数即证据。
 *   2) 擦除失败就直接返回，调用方保留 RAM 副本，下次写入时自然重试
 *   3) 编程写的是 while(FLASH_ProgramByte(...) != FLASH_COMPLETE);
 *      硬件真出错时这里会死循环，属已知风险（study/03 的 P3）
 * buf = 4(magic) + 4(保留) + 4*14(表) = 64 字节，在栈上。
 *------------------------------------------------------*/
static void flash_flush(void)
{
    uint8_t  buf[sizeof(uint32_t) * 2 + sizeof(g_table)];
    uint32_t addr = CODEBOX_FLASH_ADDR;
    uint16_t i;
    uint32_t t0, t1, t2;
    uint32_t cyc_per_ms = SystemCoreClock / 1000u;
    uint32_t cyc_per_us = SystemCoreClock / 1000000u;

    /* 构建镜像: 魔数 + 保留 + 表 */
    {
        uint32_t magic = CODEBOX_MAGIC;
        memcpy(buf + 0, &magic, 4);
        memset(buf + 4, 0, 4);
        memcpy(buf + 8, g_table, sizeof(g_table));
    }

    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                    FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);

    t0 = Delay_CycNow();
    if (FLASH_EraseSector(CODEBOX_SECTOR, CODEBOX_VOLTAGE) != FLASH_COMPLETE)
    {
        t1 = Delay_CycNow();
        printf("[CODEBOX] flush: erase FAIL after %lu ms\r\n",
               (unsigned long)((t1 - t0) / cyc_per_ms));
        FLASH_Lock();
        return;   /* 擦除失败: 调用方保留RAM副本,下次写入时重试 */
    }
    t1 = Delay_CycNow();

    for (i = 0; i < sizeof(buf); i++)
    {
        while (FLASH_ProgramByte(addr + i, buf[i]) != FLASH_COMPLETE);
    }
    t2 = Delay_CycNow();
    FLASH_Lock();

    printf("[CODEBOX] flush: erase=%lu ms prog=%lu us total=%lu ms bytes=%u\r\n",
           (unsigned long)((t1 - t0) / cyc_per_ms),
           (unsigned long)((t2 - t1) / cyc_per_us),
           (unsigned long)((t2 - t0) / cyc_per_ms),
           (unsigned)sizeof(buf));
}

/* 从Flash加载取件码表。魔数不匹配(空白或损坏)时,重置表为空并写入新副本。 */
/*------------------------------------------------------
 * flash_load - 从 Flash 第 11 扇区把码表加载进 RAM
 *
 * 先校验魔数：不匹配（芯片是空的、或扇区被别的程序写过）就清零 RAM 表并
 * 立刻写一份回去，保证"从第一次上电起格式就是对的"。
 * 校验通过才 memcpy 整张表；此后所有查询都只读 RAM，不再碰 Flash。
 *------------------------------------------------------*/
static void flash_load(void)
{
    const uint8_t *p = (const uint8_t *)CODEBOX_FLASH_ADDR;
    uint32_t magic;
    memcpy(&magic, p, 4);
    if (magic != CODEBOX_MAGIC)
    {
        memset(g_table, 0, sizeof(g_table));
        flash_flush();
        return;
    }
    memcpy(g_table, p + 8, sizeof(g_table));
}

/* ---------- 公共API ---------- */

/*------------------------------------------------------
 * CodeBox_Init - 上电初始化码表（加载 + 打印当前占用情况）
 *
 * 只读 Flash（除非魔数不对才写一次）。逐箱打印"码 + 手机号"是故意的：
 * 开机日志里就能看出码表有没有丢，不用等到取件失败才发现。
 *------------------------------------------------------*/
void CodeBox_Init(void)
{
    uint8_t i;
    flash_load();
    printf("[CODEBOX] Init: %d boxes used\r\n", CodeBox_CountUsed());
    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        if (g_table[i].in_use)
            printf("[CODEBOX]   box%d code=%.6s phone=%.6s\r\n",
                   i + 1, g_table[i].code, g_table[i].phone);
    }
}

/*------------------------------------------------------
 * CodeBox_Deposit - 投件：找空箱、生成取件码、落盘
 *
 * 返回箱号（1..CODEBOX_COUNT），0 表示 4 个箱子全满。
 * 流程：找第一个 in_use==0 的槽 -> 填 box_id/phone -> gen_code() 生成码
 * -> 拷给调用方（out_code 可为 NULL）-> 整表写回 Flash。
 * 注意 flash_flush() 会停住 CPU（见该函数说明），所以投件开门的瞬间会有
 * 一次短暂停顿，这是 Flash 擦除的固有代价，不是 bug。
 *------------------------------------------------------*/
uint8_t CodeBox_Deposit(const uint8_t phone[PHONE_LEN], uint8_t out_code[CODE_LEN + 1])
{
    uint8_t i;
    uint8_t box = 0;

    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        if (!g_table[i].in_use)
        {
            box = (uint8_t)(i + 1);
            break;
        }
    }
    if (box == 0) return 0;   /* 全部已满 */

    {
        CodeEntry *e = &g_table[box - 1];
        e->box_id = box;
        e->in_use = 1;
        memcpy(e->phone, phone, PHONE_LEN);
        gen_code(phone, box, e->code);
        if (out_code)
            memcpy(out_code, e->code, CODE_LEN + 1);

        printf("[CODEBOX] Deposit: phone=%.6s -> box=%d code=%.6s\r\n",
               phone, box, e->code);
    }
    flash_flush();
    return box;
}

/* 云端SET: 将云端分配的取件码写入指定柜格,使用户可在柜机键盘输入该取件码本地取件。手机尾号留空因为云端取件基于取件码。 */
/*------------------------------------------------------
 * CodeBox_DirectSet - 云端 SET 命令：把指定箱子的码直接改成云端下发的码
 *
 * 与 Deposit 的区别：不生成码、不分配箱号，码由云端给；手机号字段清零
 * （云端取件只认码，不认手机号）。箱号越界返回 0。写完立刻落盘。
 *------------------------------------------------------*/
uint8_t CodeBox_DirectSet(uint8_t box_id, const uint8_t code[CODE_LEN])
{
    uint8_t idx;
    if (box_id < 1 || box_id > CODEBOX_COUNT) return 0;
    idx = (uint8_t)(box_id - 1);
    {
        CodeEntry *e = &g_table[idx];
        e->box_id = box_id;
        e->in_use = 1;
        memset(e->phone, 0, PHONE_LEN);
        memcpy(e->code, code, CODE_LEN);
    }
    printf("[CODEBOX] DirectSet: box=%d code=%.6s\r\n", box_id, code);
    flash_flush();
    return 1;
}

/*------------------------------------------------------
 * CodeBox_PickupByCode - 按取件码查箱号（只查询，不删码）
 *
 * 逐槽比对 in_use && memcmp(6 字节)，命中返回箱号，否则 0。
 * 这里**故意只查不删**：码的释放由 Ui_DoorDone() 在"门关好"或"30s 超时"
 * 之后调 CodeBox_Clear() 完成——门还没关就删码，用户再输一次就失效了。
 * 每槽都打一行 in_use/match，是"码明明对却取不出来"时最有效的排查信息。
 *------------------------------------------------------*/
uint8_t CodeBox_PickupByCode(const uint8_t code[CODE_LEN])
{
    uint8_t i;
    printf("[CODEBOX] PickupByCode query=%.6s\r\n", code);
    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        printf("[CODEBOX]   slot%d in_use=%d code=%.6s match=%d\r\n",
               i + 1, g_table[i].in_use, g_table[i].code,
               g_table[i].in_use && memcmp(g_table[i].code, code, CODE_LEN) == 0);
        if (g_table[i].in_use &&
            memcmp(g_table[i].code, code, CODE_LEN) == 0)
        {
            printf("[CODEBOX] HIT box=%d\r\n", g_table[i].box_id);
            return g_table[i].box_id;
        }
    }
    printf("[CODEBOX] no match\r\n");
    return 0;
}

/*------------------------------------------------------
 * CodeBox_PickupByPhone - 按手机号查箱号（语音取件的兼容路径）
 *
 * 投件时存的就是手机号，所以用户报手机号也能取件；同样只查询、不释放。
 * 命中返回箱号，否则 0。
 *------------------------------------------------------*/
uint8_t CodeBox_PickupByPhone(const uint8_t phone[PHONE_LEN])
{
    uint8_t i;
    printf("[CODEBOX] PickupByPhone query=%.6s\r\n", phone);
    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        if (g_table[i].in_use &&
            memcmp(g_table[i].phone, phone, PHONE_LEN) == 0)
            return g_table[i].box_id;
    }
    return 0;
}

/*------------------------------------------------------
 * CodeBox_Clear - 释放一个箱子（清码 + 清手机号 + 落盘）
 *
 * 本来就是空箱就直接返回，不产生无谓的 Flash 擦写。这是"取件码把箱子
 * 永久占住"的唯一出口，写坏一次就白扔一个柜格。
 *------------------------------------------------------*/
void CodeBox_Clear(uint8_t box_id)
{
    uint8_t idx;
    if (box_id < 1 || box_id > CODEBOX_COUNT) return;
    idx = (uint8_t)(box_id - 1);
    if (!g_table[idx].in_use) return;
    printf("[CODEBOX] Clear box=%d\r\n", box_id);
    g_table[idx].in_use = 0;
    g_table[idx].box_id = 0;
    memset(g_table[idx].phone, 0, PHONE_LEN);
    memset(g_table[idx].code, 0, CODE_LEN);
    flash_flush();
}

/*------------------------------------------------------
 * CodeBox_GetEntry - 读一个箱子的表项（STATUS 报文 / 管理员页面用）
 *
 * 空箱或箱号越界返回 0；out 可为 NULL（只想判断是否占用时）。
 * 拷的是 RAM 副本、不碰 Flash，所以可以高频调用（STATUS 每 2s 一次）。
 *------------------------------------------------------*/
uint8_t CodeBox_GetEntry(uint8_t box_id, CodeEntry *out)
{
    uint8_t idx;
    if (box_id < 1 || box_id > CODEBOX_COUNT) return 0;
    idx = (uint8_t)(box_id - 1);
    if (!g_table[idx].in_use) return 0;
    if (out) *out = g_table[idx];
    return 1;
}

/*------------------------------------------------------
 * CodeBox_CountUsed - 统计已占用的箱子数（0..CODEBOX_COUNT）
 *
 * 开机日志和 STATUS 报文都用它；纯 RAM 遍历，最多 4 次比较。
 *------------------------------------------------------*/
uint8_t CodeBox_CountUsed(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < CODEBOX_COUNT; i++)
        if (g_table[i].in_use) n++;
    return n;
}
