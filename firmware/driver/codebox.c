/******************************************************
**  codebox.c - 6-digit pickup code table (Flash-backed)
**
**  落盘交给 storage.c（追加式记录层，记录格式见 storage.h）。本文件只管码表语义：
**  找空箱、生成码、查码、释放箱。RAM 副本 g_table 仍是唯一查询源。
**
**  扇区 S11 @0x080E0000 (128KB)。本板丝印 STM32F407VET6 标称 512KB
**  (末扇区应为 S7 @0x08060000)，但 2026-11-30 实测 S11 可擦写且 S4-S7
**  首字全 FFFFFFFF -> 实际可用 Flash 超出标称值；换真 512KB VE 板会静默失效。
**  证据: 2026-11-30 的 O0 优化 Flash 容量实测（写入放大与扇区寿命）
**
**  Code generation: simple xorshift LFSR seeded from the 6 phone digits
**  and box_id. Produces 6 ASCII digits. Not cryptographically secure;
**  adequate for a 4-box parcel locker.
******************************************************/
#include "codebox.h"
#include "delay.h"
#include "storage.h"
#include <stdio.h>
#include <string.h>

/* 只用于读旧格式（整擦整写时代）的遗留镜像，做一次性迁移 */
#define CODEBOX_LEGACY_ADDR  0x080E0000UL

static CodeEntry g_table[CODEBOX_COUNT];

/* 载荷长度必须与 storage 层一致，否则落盘会静默截断 */
typedef char codebox_payload_size_check[(sizeof(g_table) == STORAGE_PAYLOAD) ? 1 : -1];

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

/*------------------------------------------------------
 * legacy_load - 一次性迁移：读旧格式（整擦整写时代）的镜像
 *
 * 旧布局：偏移 0 = CODEBOX_MAGIC(0xCFB88125)，偏移 8 = 码表。
 * 命中就把表拷出来，由 CodeBox_Init 追加成第一条新格式记录。
 * **迁移不擦除**：旧镜像原地留着当废弃槽，新记录追加到偏移 68。
 * 反复上电也幂等——第二次上电扫描就能找到新格式记录，不会再走这里。
 *------------------------------------------------------*/
static uint8_t legacy_load(void)
{
    const uint8_t *p = (const uint8_t *)CODEBOX_LEGACY_ADDR;
    uint32_t magic;
    memcpy(&magic, p, 4);
    if (magic != CODEBOX_MAGIC) return 0;
    memcpy(g_table, p + 8, sizeof(g_table));
    return 1;
}

/* ---------- 公共API ---------- */

/*------------------------------------------------------
 * CodeBox_Init - 上电初始化码表（扫描 + 必要时迁移/格式化 + 打印占用）
 *
 * Storage_Init 扫完 1927 个槽找最新有效记录。找不到就分两种情况：
 * 旧格式镜像还在 -> 迁移；扇区全空 -> 写一条空表建立格式。
 * 逐箱打印"码 + 手机号"是故意的：开机日志里就能看出码表有没有丢。
 *------------------------------------------------------*/
void CodeBox_Init(void)
{
    uint8_t i;
    uint8_t dirty = 0;

    Storage_Init();
    if (!Storage_Load((uint8_t *)g_table))
    {
        if (legacy_load())
            printf("[CODEBOX] migrate legacy table -> append seq 1\r\n");
        else
            memset(g_table, 0, sizeof(g_table));
        Storage_Save((const uint8_t *)g_table);
    }

    /* 清掉 box_id 非法的孤儿记录：云端 SET 指令写进来的条目 box_id=0，
     * 查询时永远返回 0（取不出来也放不回去），白占一个格口。 */
    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        if (g_table[i].in_use &&
            (g_table[i].box_id < 1 || g_table[i].box_id > CODEBOX_COUNT))
        {
            printf("[CODEBOX] drop orphan slot%u code=%.6s\r\n",
                   (unsigned)(i + 1), g_table[i].code);
            memset(&g_table[i], 0, sizeof(g_table[i]));
            dirty = 1;
        }
    }

    /* 演示种子：清完还是全空，就给 1 号格口放一个固定码，
     * 免得每回演示都要先走一遍投件。取件成功后按规则作废，
     * 下次上电（表又空了）会重新种上。关掉：CODEBOX_DEMO_SEED 改 0。 */
#define CODEBOX_DEMO_SEED 1
#if CODEBOX_DEMO_SEED
    if (CodeBox_CountUsed() == 0)
    {
        g_table[0].box_id = 1;
        g_table[0].in_use = 1;
        memset(g_table[0].phone, '0', PHONE_LEN);
        memcpy(g_table[0].code, DEMO_CODE, CODE_LEN);
        dirty = 1;
        printf("[CODEBOX] demo seed: box1 code=" DEMO_CODE "\r\n");
    }
#endif

    if (dirty) Storage_Save((const uint8_t *)g_table);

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
 * 落盘是追加一条 68 字节记录（约 1ms），不再整擦扇区。只有扇区写满
 * （1927 条之后）那一次才会擦除并冻结整机约 1 秒，见 storage.c。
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
    Storage_Save((const uint8_t *)g_table);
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
    Storage_Save((const uint8_t *)g_table);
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
    Storage_Save((const uint8_t *)g_table);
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
