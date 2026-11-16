/******************************************************
**  XPT2046 电阻触摸驱动 (软件SPI)
**  引脚: T_CS=PA0  T_IRQ=PA1  T_CLK=PE7  T_DIN=PE8  T_DO=PE9
**  移植自厂家 Demo_STM32F407ZGT6_Software_SPI/TOUCH/touch.c
**  - 厂家SPI时序(发命令后等6us转换, 16位读取取高12位)
**  - 5次采样排序去极值平均 + 二次采样偏差滤波
**  - 横屏 touchtype=1: 交换X/Y读取命令(CMD_RDX=0x90, CMD_RDY=0xD0)
**  - 线性变换: 屏幕坐标 = fac * raw + off (正系数)
**  去掉厂家24CXX EEPROM存储, 参数用touch.h宏
******************************************************/
#include "touch.h"
#include "delay.h"
#include "app_rtos.h"     /* Touch_Task: App_UiPost + App_Ms */

/* ---------------- 引脚操作 ---------------- */
#define T_CS(x)    GPIO_WriteBit(GPIOA, GPIO_Pin_0, (BitAction)(x))
#define T_IRQ()    GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_1)
#define T_CLK(x)   GPIO_WriteBit(GPIOE, GPIO_Pin_7, (BitAction)(x))
#define T_DIN(x)   GPIO_WriteBit(GPIOE, GPIO_Pin_8, (BitAction)(x))
#define T_DO()     GPIO_ReadInputDataBit(GPIOE, GPIO_Pin_9)

/* 横屏 touchtype=1: X/Y方向与屏幕相反, 交换命令(厂家TP_Get_Adjdata逻辑) */
#define CMD_RDX   0x90    /* 读"屏幕X"对应的AD通道 */
#define CMD_RDY   0xD0    /* 读"屏幕Y"对应的AD通道 */

#define READ_TIMES  5     /* 采样次数 */
#define LOST_VAL    1     /* 排序后丢弃的最大/最小值个数 */
#define ERR_RANGE   50    /* 二次采样允许偏差 */

/*------------------------------------------------------
 * Touch_Init - 触摸屏 GPIO 初始化（软件 SPI + 中断脚）
 *
 * PA0=CS、PA1=IRQ（上拉输入，低有效）、PE7=CLK、PE8=DIN（推挽输出）、
 * PE9=DO（上拉输入）。这里不启动任何定时器/中断，采样完全由 Touch_Task
 * 轮询 T_IRQ 完成——所以"触摸响应"的实时性取决于任务节拍而不是中断。
 *------------------------------------------------------*/
void Touch_Init(void)
{
    GPIO_InitTypeDef g;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA | RCC_AHB1Periph_GPIOE, ENABLE);

    /* PA0=T_CS 推挽输出 */
    g.GPIO_Pin   = GPIO_Pin_0;
    g.GPIO_Mode  = GPIO_Mode_OUT;
    g.GPIO_OType = GPIO_OType_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOA, &g);
    T_CS(1);

    /* PA1=T_IRQ 上拉输入 */
    g.GPIO_Pin  = GPIO_Pin_1;
    g.GPIO_Mode = GPIO_Mode_IN;
    g.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIOA, &g);

    /* PE7=T_CLK PE8=T_DIN 推挽输出 */
    g.GPIO_Pin   = GPIO_Pin_7 | GPIO_Pin_8;
    g.GPIO_Mode  = GPIO_Mode_OUT;
    g.GPIO_OType = GPIO_OType_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOE, &g);
    T_CLK(0);
    T_DIN(0);

    /* PE9=T_DO 上拉输入 */
    g.GPIO_Pin  = GPIO_Pin_9;
    g.GPIO_Mode = GPIO_Mode_IN;
    g.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIOE, &g);
}

/* 向触摸IC写一个字节 (厂家TP_Write_Byte: 数据在TCLK=0设置, 上升沿锁存) */
/*------------------------------------------------------
 * TP_Write_Byte - 软件 SPI 向 XPT2046 写一个字节（MSB 在前）
 *
 * 数据在 CLK=0 时建立、上升沿被芯片锁存；每 bit 之间 delay_us(1) 保证
 * 时序余量。软件 SPI 慢，但触摸采样只有 5 次/50ms，够用。
 *------------------------------------------------------*/
static void TP_Write_Byte(uint8_t num)
{
    uint8_t count;
    for (count = 0; count < 8; count++)
    {
        T_DIN((num & 0x80) ? 1 : 0);
        num <<= 1;
        T_CLK(0);
        delay_us(1);
        T_CLK(1);      /* 上升沿有效 */
    }
}

/* 读AD转换值 (厂家TP_Read_AD: 高12位有效) */
/*------------------------------------------------------
 * TP_Read_AD - 读一次指定通道的 AD 值（12 位）
 *
 * 时序：拉低 CS -> 发命令字 -> 等 6us 转换 -> 打 1 个时钟清 BUSY ->
 * 读 16 位再右移 4 位取高 12 位 -> 释放 CS。这就是 XPT2046/ADS7846 的
 * 标准读法，任何一步少一个 delay 都会读到 0 或全 1。
 *------------------------------------------------------*/
static uint16_t TP_Read_AD(uint8_t cmd)
{
    uint8_t  count;
    uint16_t num = 0;

    T_CLK(0);
    T_DIN(0);
    T_CS(0);                       /* 选中触摸IC */
    TP_Write_Byte(cmd);            /* 发命令字 */
    delay_us(6);                   /* ADS7846转换时间最长6us */
    T_CLK(0); delay_us(1);
    T_CLK(1); delay_us(1);         /* 1个时钟清BUSY */
    T_CLK(0);

    for (count = 0; count < 16; count++)   /* 读16位, 只有高12位有效 */
    {
        num <<= 1;
        T_CLK(0); delay_us(1);    /* 下降沿数据移出 */
        T_CLK(1);
        if (T_DO()) num++;
    }
    num >>= 4;                     /* 取高12位 */
    T_CS(1);                       /* 释放片选 */
    return num;
}

/* 多次采样排序去极值平均 (厂家TP_Read_XOY) */
/*------------------------------------------------------
 * TP_Read_XOY - 采 5 次、排序、去掉最大最小各 1 个、取中间 3 个平均
 *
 * 手指导电噪声和屏体抖动会让单次 AD 值跳几十个码，直接用来判坐标会
 * "点不中"。buf[READ_TIMES] 只有 5 个 uint16_t（10 字节），排序是插入式
 * 选择排序——数据量这么小，冒泡/选择都无所谓。
 *------------------------------------------------------*/
static uint16_t TP_Read_XOY(uint8_t cmd)
{
    uint16_t i, j;
    uint16_t buf[READ_TIMES];
    uint16_t sum = 0, temp;

    for (i = 0; i < READ_TIMES; i++) buf[i] = TP_Read_AD(cmd);

    for (i = 0; i < READ_TIMES - 1; i++)      /* 升序排序 */
        for (j = i + 1; j < READ_TIMES; j++)
            if (buf[i] > buf[j]) { temp = buf[i]; buf[i] = buf[j]; buf[j] = temp; }

    for (i = LOST_VAL; i < READ_TIMES - LOST_VAL; i++) sum += buf[i];
    temp = sum / (READ_TIMES - 2 * LOST_VAL);
    return temp;
}

/* 读一次X/Y (厂家TP_Read_XY) */
/*------------------------------------------------------
 * TP_Read_XY - 读一次 X/Y 原始值（各自走 5 次采样平均）
 *
 * CMD_RDX / CMD_RDY 已经按横屏方向做了交换，所以这里拿到的"X"就是屏幕上
 * 的 X。常量返回 1 是为了与厂家的调用链保持一致（目前不会失败）。
 *------------------------------------------------------*/
static uint8_t TP_Read_XY(uint16_t *x, uint16_t *y)
{
    *x = TP_Read_XOY(CMD_RDX);
    *y = TP_Read_XOY(CMD_RDY);
    return 1;
}

/* 连续读两次, 偏差<ERR_RANGE才接受 (厂家TP_Read_XY2) */
/*------------------------------------------------------
 * TP_Read_XY2 - 连续读两组，偏差小于 ERR_RANGE 才认为有效
 *
 * 第二层滤波：手指按下的瞬间（或抬起前）读数会剧烈跳变，两次结果差得
 * 太远就整组丢弃（返回 0），宁可这一拍没采样，也不要把"半按"的坐标
 * 当成一次点击。通过时取两组平均。
 *------------------------------------------------------*/
static uint8_t TP_Read_XY2(uint16_t *x, uint16_t *y)
{
    uint16_t x1, y1, x2, y2;

    if (!TP_Read_XY(&x1, &y1)) return 0;
    if (!TP_Read_XY(&x2, &y2)) return 0;

    if (((x2 <= x1 && x1 < x2 + ERR_RANGE) || (x1 <= x2 && x2 < x1 + ERR_RANGE)) &&
        ((y2 <= y1 && y1 < y2 + ERR_RANGE) || (y1 <= y2 && y2 < y1 + ERR_RANGE)))
    {
        *x = (x1 + x2) / 2;
        *y = (y1 + y2) / 2;
        return 1;
    }
    return 0;
}

/* 读原始AD值(已按touchtype交换命令), 1=成功 */
/*------------------------------------------------------
 * Touch_ReadRaw - 读一次原始 AD（供标定用）
 *
 * 先看 T_IRQ 是否有触摸，再走两次采样校验。返回值是裸 AD 码，不做线性
 * 变换——touch.h 里的 TOUCH_XFAC/XOFF 这些标定参数就是靠它调出来的。
 *------------------------------------------------------*/
uint8_t Touch_ReadRaw(uint16_t *rx, uint16_t *ry)
{
    if (T_IRQ() != Bit_RESET) return 0;   /* 无触摸 */
    return TP_Read_XY2(rx, ry);
}

/* 扫描: 1=按下, sx/sy=屏幕坐标(已线性变换并限幅), rx/ry=原始AD(可传0) */
/*------------------------------------------------------
 * Touch_Scan - 扫一次触摸，给出屏幕坐标
 *
 * 流程：T_IRQ 低（有触摸）-> TP_Read_XY2 拿原始值 -> 线性变换
 *   screen = fac * raw + off
 * -> 限幅到 [0, LCD_W-1] / [0, LCD_H-1]。
 * sx/sy 是换算后的屏幕坐标，rx/ry 是原始 AD（可为 NULL，标定时才需要）。
 * 返回 1 = 这一次采到了有效触点。
 *------------------------------------------------------*/
uint8_t Touch_Scan(uint16_t *sx, uint16_t *sy, uint16_t *rx, uint16_t *ry)
{
    uint16_t rawx, rawy;
    int32_t  vx, vy;

    if (T_IRQ() != Bit_RESET) return 0;   /* 无触摸 */
    if (!TP_Read_XY2(&rawx, &rawy)) return 0;

    if (rx) *rx = rawx;
    if (ry) *ry = rawy;

    vx = (int32_t)(TOUCH_XFAC * rawx + TOUCH_XOFF);
    vy = (int32_t)(TOUCH_YFAC * rawy + TOUCH_YOFF);

    if (vx < 0) vx = 0;  else if (vx >= LCD_W) vx = LCD_W - 1;
    if (vy < 0) vy = 0;  else if (vy >= LCD_H) vy = LCD_H - 1;

    *sx = (uint16_t)vx;
    *sy = (uint16_t)vy;
    return 1;
}

/* ==================== FreeRTOS 触摸任务 ====================
 * 原来主循环里"Touch_Scan + 消抖 + 状态机分发"是每 5ms 走一遍的；
 * 这里只保留采样/消抖并把结果投递出去，状态机由 UI 任务处理。
 *
 * 按下期间每 TOUCH_REPEAT_MS 复投一次 td_held=1: 标题栏的 3s 长按是靠
 * State_Menu 被逐次调用累加 s_title_hold 实现的, 手指划出按钮后也必须
 * 再收到一次 td_held=1 才能发现解绑。
 */
/*------------------------------------------------------
 * Touch_Post - 把一次触摸采样打包成 EV_TOUCH 投给 ui 任务
 *
 * held = 1 表示"按下/仍按住"，0 表示"抬起"。ev 是栈上的 104 字节结构体，
 * App_UiPost() 会按值拷贝进队列，所以出栈即失效也没关系；队列满时这条
 * 采样会被丢弃并计数（touch 任务绝不阻塞）。
 *------------------------------------------------------*/
static void Touch_Post(uint8_t held, uint16_t x, uint16_t y)
{
    app_evt_t ev;
    ev.kind    = EV_TOUCH;
    ev.a       = held;
    ev.b       = 0;
    ev.c       = 0;
    ev.x       = x;
    ev.y       = y;
    ev.text[0] = 0;
    App_UiPost(&ev);
}

/*------------------------------------------------------
 * Touch_Task - 触摸采样任务（优先级 4，TOUCH_SAMPLE_MS 自节拍）
 *
 * 只做三件事：采样、消抖、把事件投出去。所有按钮判定与界面逻辑都在
 * ui 任务里，所以这里完全不认识 s_state。
 *
 * 消抖规则：
 *   按下：连续 2 次采到触点才认为真按下（press_cnt >= 2）
 *   抬起：连续 4 次采不到才认为真抬起（rel_cnt >= 4）
 *   按住期间每 TOUCH_REPEAT_MS 复投一次 held=1——标题栏 3s 长按是靠
 *   ui 反复被调用累加实现的；手指划出按钮后也必须再收到一次 held=1，
 *   按钮才会发现"已经不在框内"而解除按下态。
 *------------------------------------------------------*/
void Touch_Task(void *arg)
{
    uint16_t lx = 0, ly = 0, rx = 0, ry = 0;
    uint8_t  td;
    uint8_t  td_held   = 0;
    uint8_t  press_cnt = 0;
    uint8_t  rel_cnt   = 0;
    uint32_t last_rep  = 0;

    (void)arg;

    for (;;)
    {
        td = Touch_Scan(&lx, &ly, &rx, &ry);
        if (td) { if (press_cnt < 255) press_cnt++; rel_cnt = 0; }
        else    { if (rel_cnt   < 255) rel_cnt++;   press_cnt = 0; }

        if (!td_held && press_cnt >= 2) { td_held = 1; last_rep = 0; }

        if (td_held && rel_cnt >= 4)
        {
            td_held = 0;
            Touch_Post(0, lx, ly);
        }
        else if (td_held &&
                 (last_rep == 0 ||
                  (int32_t)(App_Ms() - last_rep) >= (int32_t)TOUCH_REPEAT_MS))
        {
            last_rep = App_Ms();
            Touch_Post(1, lx, ly);
        }

        if (!td_held) last_rep = 0;

        vTaskDelay(pdMS_TO_TICKS(TOUCH_SAMPLE_MS));
    }
}
