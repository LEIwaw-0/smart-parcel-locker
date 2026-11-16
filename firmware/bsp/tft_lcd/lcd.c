/******************************************************
**  ST7796S 4.0英寸SPI液晶屏驱动 (软件SPI)
**  芯片: ST7796S, 480x320分辨率, RGB565
**  引脚: CS=PA4 DC=PB0 RST=PB1 BLK=PB2
**        SCK=PA5 MISO=PA6 MOSI=PA7
**  移植自厂家 Demo_STM32F407ZGT6_Software_SPI/LCD/lcd.c
******************************************************/
#include "lcd.h"
#include "delay.h"
#include "font.h"

/* ---------------- 引脚定义宏 ---------------- */
#define LCD_CS(x)    GPIO_WriteBit(GPIOA, GPIO_Pin_4, (BitAction)(x))
#define LCD_DC(x)    GPIO_WriteBit(GPIOB, GPIO_Pin_0, (BitAction)(x))
#define LCD_RST(x)   GPIO_WriteBit(GPIOB, GPIO_Pin_1, (BitAction)(x))
#define LCD_BLK(x)   GPIO_WriteBit(GPIOB, GPIO_Pin_2, (BitAction)(x))

/* 软件SPI引脚宏 */
#define LCD_SCK(x)   GPIO_WriteBit(GPIOA, GPIO_Pin_5, (BitAction)(x))
#define LCD_MOSI(x)  GPIO_WriteBit(GPIOA, GPIO_Pin_7, (BitAction)(x))
#define LCD_MISO()   GPIO_ReadInputDataBit(GPIOA, GPIO_Pin_6)

/* 默认显示方向: MADCTL=0x68 */

/* ---------------- 软件SPI (移植自厂家SPIv_WriteData) ---------------- */
/*------------------------------------------------------
 * LCD_SPI_Wr - 软件 SPI 写一个字节到屏（MSB 先出）
 *
 * 只有在 SCK 上升沿屏才采样 MOSI，所以顺序固定为"先摆数据、再拉 SCK"。
 * 软件 SPI 不用外设、不占中断，代价是最大刷新率被 GPIO 翻转速度限制住
 * ——这正是本工程"只刷局部区域"的动机。
 *------------------------------------------------------*/
static void LCD_SPI_Wr(uint8_t d)
{
    uint8_t i;
    for (i = 0; i < 8; i++)
    {
        LCD_MOSI((d & 0x80) ? 1 : 0);
        d <<= 1;
        LCD_SCK(0);
        LCD_SCK(1);   /* 上升沿采样 */
    }
}

/*------------------------------------------------------
 * LCD_SPI_Rd - 软件 SPI 从屏读一个字节（极少用）
 *
 * 只在 LCD_ReadID() 里用：ST7796S 的 SPI 读需要 dummy 时钟，且 MISO 只在
 * 特定命令后才有效，所以读回的数据只能当"探测"用，不能当配置回读。
 *------------------------------------------------------*/
static uint8_t LCD_SPI_Rd(void)
{
    uint8_t i, d = 0;
    for (i = 0; i < 8; i++)
    {
        LCD_SCK(0);
        LCD_SCK(1);
        d <<= 1;
        if (LCD_MISO()) d |= 1;
    }
    return d;
}

/* ---------------- 命令/数据写 (移植自厂家LCD_WR_REG/LCD_WR_DATA) ---------------- */
/*------------------------------------------------------
 * LCD_WriteCmd - 写一条命令（DC=0）
 *
 * 片选在整条命令期间拉低，写完立即释放——多条命令之间必须重新拉 CS，
 * 屏才认。这也是 LCD_Fill() 把 CS 拉低后连续写像素的原因（性能）。
 *------------------------------------------------------*/
void LCD_WriteCmd(uint8_t cmd)
{
    LCD_CS(0);
    LCD_DC(0);      /* DC=0 表示命令 */
    LCD_SPI_Wr(cmd);
    LCD_CS(1);
}

/*------------------------------------------------------
 * LCD_WriteData - 写一个数据字节（DC=1）
 *
 * 与 LCD_WriteCmd() 唯一的区别就是 DC 电平；命令后的参数、显存像素
 * 都走这里。
 *------------------------------------------------------*/
void LCD_WriteData(uint8_t d)
{
    LCD_CS(0);
    LCD_DC(1);      /* DC=1 表示数据 */
    LCD_SPI_Wr(d);
    LCD_CS(1);
}

/* ---------------- GPIO初始化 ---------------- */
/*------------------------------------------------------
 * LCD_GPIO_Init - LCD 相关 GPIO 初始化并置空闲电平
 *
 * PB0=DC / PB1=RST / PB2=BLK 与 PA4=CS / PA5=SCK / PA7=MOSI 全部推挽输出，
 * PA6=MISO 上拉输入。最后把 CS/DC 拉高、SCK/MOSI 拉低，避免上电瞬间
 * 在屏的 SPI 上留下毛刺（毛刺可能被当成命令）。
 *------------------------------------------------------*/
static void LCD_GPIO_Init(void)
{
    GPIO_InitTypeDef g;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA | RCC_AHB1Periph_GPIOB, ENABLE);

    /* PB0=DC PB1=RST PB2=BLK 输出推挽 */
    g.GPIO_Pin   = GPIO_Pin_0 | GPIO_Pin_1 | GPIO_Pin_2;
    g.GPIO_Mode  = GPIO_Mode_OUT;
    g.GPIO_OType = GPIO_OType_PP;
    g.GPIO_Speed = GPIO_Speed_50MHz;
    g.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOB, &g);

    /* PA4=CS PA5=SCK PA7=MOSI 输出推挽 */
    g.GPIO_Pin   = GPIO_Pin_4 | GPIO_Pin_5 | GPIO_Pin_7;
    GPIO_Init(GPIOA, &g);

    /* PA6=MISO 输入上拉 */
    g.GPIO_Pin  = GPIO_Pin_6;
    g.GPIO_Mode = GPIO_Mode_IN;
    g.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIOA, &g);

    /* 空闲状态 */
    LCD_CS(1);
    LCD_DC(1);
    LCD_SCK(0);
    LCD_MOSI(0);
}

/* ---------------- 硬件复位 (移植自厂家LCD_RESET) ---------------- */
/*------------------------------------------------------
 * LCD_Reset - LCD 硬件复位（RST 低 100ms，再高 50ms）
 *
 * 时序不能缩短：ST7796S 上电后内部稳压与振荡器需要这段时间才能稳定，
 * 短了会出现"偶尔白屏/花屏"。DoOpenBox() 之后也会再调 LCD_Init()，
 * 靠的正是这条复位 + 整套初始化序列从 EMI 干扰中恢复。
 *------------------------------------------------------*/
static void LCD_Reset(void)
{
    LCD_RST(0);
    delay_ms(100);
    LCD_RST(1);
    delay_ms(50);
}

/* ---------------- ST7796S初始化 (移植自厂家官方代码) ---------------- */
/*------------------------------------------------------
 * LCD_Init - ST7796S 完整初始化（复位 + 厂家序列 + 开显示 + 正方向）
 *
 * 关键顺序（都是实测踩出来的，不要重排）：
 *   1) 命令扩展 0xF0=C3/96，才能写后面那些厂商寄存器
 *   2) MADCTL(0x36)=0x68 设初始扫屏方向，0x3A=0x05 选 16 位 RGB565
 *   3) 电源/时序寄存器（B0..B7、C2、A7）+ 正负 gamma（E0/E1）
 *   4) 0x11 退出睡眠（等 120ms）-> 0x29 开显示（等 20ms）
 *   5) 开背光、先清一次屏；**0x29 稳定之后**再写 0x36=0x28 修正为横屏，
 *      否则 MV 位异常会导致地址错位（画出来是错位的条纹）
 *
 * 因为继电器 EMI 会让屏控制器跑飞，开箱流程里会重新调用一次本函数。
 *------------------------------------------------------*/
void LCD_Init(void)
{
    LCD_GPIO_Init();
    LCD_Reset();

    /* ===== ST7796S初始化序列 (按原厂，一步一步来) ===== */
    LCD_WriteCmd(0xF0); LCD_WriteData(0xC3);   /* 命令扩展2 partI */
    LCD_WriteCmd(0xF0); LCD_WriteData(0x96);   /* 命令扩展2 partII */

    LCD_WriteCmd(0x36); LCD_WriteData(0x68);   /* MADCTL初始值 */
    LCD_WriteCmd(0x3A); LCD_WriteData(0x05);   /* 数据格式: 16位RGB565 */

    LCD_WriteCmd(0xB0); LCD_WriteData(0x80);
    LCD_WriteCmd(0xB6); LCD_WriteData(0x00); LCD_WriteData(0x02);
    LCD_WriteCmd(0xB5); LCD_WriteData(0x02); LCD_WriteData(0x03); LCD_WriteData(0x00); LCD_WriteData(0x04);
    LCD_WriteCmd(0xB1); LCD_WriteData(0x80); LCD_WriteData(0x10);
    LCD_WriteCmd(0xB4); LCD_WriteData(0x00);
    LCD_WriteCmd(0xB7); LCD_WriteData(0xC6);
    LCD_WriteCmd(0xC5); LCD_WriteData(0x24);
    LCD_WriteCmd(0xE4); LCD_WriteData(0x31);
    LCD_WriteCmd(0xE8);
    LCD_WriteData(0x40); LCD_WriteData(0x8A); LCD_WriteData(0x00); LCD_WriteData(0x00);
    LCD_WriteData(0x29); LCD_WriteData(0x19); LCD_WriteData(0xA5); LCD_WriteData(0x33);

    LCD_WriteCmd(0xC2);   /* 无参数命令 */
    LCD_WriteCmd(0xA7);   /* 无参数命令 */

    /* 正gamma校正 */
    LCD_WriteCmd(0xE0);
    LCD_WriteData(0xF0); LCD_WriteData(0x09); LCD_WriteData(0x13); LCD_WriteData(0x12);
    LCD_WriteData(0x12); LCD_WriteData(0x2B); LCD_WriteData(0x3C); LCD_WriteData(0x44);
    LCD_WriteData(0x4B); LCD_WriteData(0x1B); LCD_WriteData(0x18); LCD_WriteData(0x17);
    LCD_WriteData(0x1D); LCD_WriteData(0x21);

    /* 负gamma校正 */
    LCD_WriteCmd(0xE1);
    LCD_WriteData(0xF0); LCD_WriteData(0x09); LCD_WriteData(0x13); LCD_WriteData(0x0C);
    LCD_WriteData(0x0D); LCD_WriteData(0x27); LCD_WriteData(0x3B); LCD_WriteData(0x44);
    LCD_WriteData(0x4D); LCD_WriteData(0x0B); LCD_WriteData(0x17); LCD_WriteData(0x17);
    LCD_WriteData(0x1D); LCD_WriteData(0x21);

    LCD_WriteCmd(0x36); LCD_WriteData(0xEC);   /* MADCTL第二次写 */
    LCD_WriteCmd(0xF0); LCD_WriteData(0xC3);   /* 命令扩展partI 恢复原值(实测才work) */
    LCD_WriteCmd(0xF0); LCD_WriteData(0x69);   /* 命令扩展2 partII */

    LCD_WriteCmd(0x13);   /* 进入正常显示模式 */
    LCD_WriteCmd(0x11);   /* 退出睡眠 */
    delay_ms(120);
    LCD_WriteCmd(0x29);   /* 开显示 */
    delay_ms(20);

    LCD_BLK(1);                        /* 开背光 */
    LCD_Clear(COLOR_WHITE);           /* 先清一次屏(0xEC方向, 等display on稳定) */

    /* 行列：480x320 需在0x29稳定后写0x36，否则MV位异常导致地址错位 */
    LCD_WriteCmd(0x36); LCD_WriteData(0x28);
    delay_ms(20);
    LCD_Clear(COLOR_WHITE);           /* 方向修正后再次清屏 */
}

/*------------------------------------------------------
 * LCD_ReadID - 读屏 ID（0xD3 命令，取第 3/4 个返回字节）
 *
 * 只用于开机自检/排线确认：读不到或读到 0x0000/0xFFFF 通常意味着
 * CS/DC/SCK/MOSI 接错或屏没供电。软件 SPI 读时序不严格，结果只能当参考。
 *------------------------------------------------------*/
uint16_t LCD_ReadID(void)
{
    uint16_t id;
    LCD_CS(0);
    LCD_DC(0);
    LCD_SPI_Wr(0xD3);
    LCD_DC(1);
    (void)LCD_SPI_Rd();
    (void)LCD_SPI_Rd();
    id  = (uint16_t)LCD_SPI_Rd() << 8;
    id |= LCD_SPI_Rd();
    LCD_CS(1);
    return id;
}

/* ---------------- 背光控制 ---------------- */
/*------------------------------------------------------
 * LCD_Backlight - 背光开关（PB2）
 *
 * 开箱流程里会先关背光再吸合继电器：背光是整机最大的持续负载，
 * 先卸掉它，5V 电源在继电器吸合瞬间的跌落会小很多（防屏复位/花屏）。
 *------------------------------------------------------*/
void LCD_Backlight(uint8_t on)
{
    LCD_BLK(on ? 1 : 0);
}

/* ---------------- 设置显示区域 (移植自厂家LCD_SetWindows) ---------------- */
/*------------------------------------------------------
 * LCD_SetWindow - 设置绘图窗口，并进入"写显存"模式
 *
 * 先写 0x2A（列起止）和 0x2B（行起止）各两个 16 位参数，最后写 0x2C。
 * 0x2C 之后所有数据写入都会自动在窗口内推进光标（到边缘自动折行），
 * 所以 LCD_Fill/LCD_ShowChar 都是"开一次窗 + 连续写"。
 * 参数不做边界检查，调用者负责（LCD_Fill 里有夹紧）。
 *------------------------------------------------------*/
void LCD_SetWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
        LCD_WriteCmd(0x2A);   /* 列地址设置 */
    LCD_WriteData((uint8_t)(x1 >> 8));
    LCD_WriteData((uint8_t)(x1 & 0xFF));
    LCD_WriteData((uint8_t)(x2 >> 8));
    LCD_WriteData((uint8_t)(x2 & 0xFF));
    LCD_WriteCmd(0x2B);   /* 行地址设置 */
    LCD_WriteData((uint8_t)(y1 >> 8));
    LCD_WriteData((uint8_t)(y1 & 0xFF));
    LCD_WriteData((uint8_t)(y2 >> 8));
    LCD_WriteData((uint8_t)(y2 & 0xFF));
    LCD_WriteCmd(0x2C);   /* 写GRAM */
}

/* ---------------- 画点 ---------------- */
/*------------------------------------------------------
 * LCD_DrawPoint - 画一个像素（带边界检查）
 *
 * 每个点都"开窗 + 翻 CS"，是所有绘图函数里最慢的一个，只给画线/画圆/
 * 圆角这类点很多但面积很小的场景用；大面积上色必须走 LCD_Fill()。
 *------------------------------------------------------*/
void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= LCD_W || y >= LCD_H) return;
    LCD_SetWindow(x, y, x, y);
    LCD_CS(0); LCD_DC(1);
    LCD_SPI_Wr((uint8_t)(color >> 8));
    LCD_SPI_Wr((uint8_t)(color & 0xFF));
    LCD_CS(1);
}

/* ---------------- 清屏 ---------------- */
/*------------------------------------------------------
 * LCD_Clear - 整屏刷成一种颜色
 *
 * 直接把整屏交给 LCD_Fill()：一次开窗、CS 全程拉低、连续写 480*320 个
 * 像素，是 SPI 屏上唯一可接受的全屏刷新方式（逐点画要慢上百倍）。
 *------------------------------------------------------*/
void LCD_Clear(uint16_t color)
{
    LCD_Fill(0, 0, LCD_W - 1, LCD_H - 1, color);
}

/* ---------------- 区域填充 (连续写, 不每个点翻转CS) ---------------- */
/*------------------------------------------------------
 * LCD_Fill - 矩形区域填充（连续写像素，性能主力）
 *
 * 三步：先把越界坐标夹到屏内并剔除退化矩形（x1>x2 等）-> 开窗 ->
 * CS 保持低电平连续写 n 个 RGB565 像素 -> 释放 CS。
 * 同一面积下，调用一次 LCD_Fill 比逐点画快一到两个数量级，所以界面里
 * 所有"底色/清行/清带"都走这里。
 *------------------------------------------------------*/
void LCD_Fill(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    uint32_t n;
    if (x2 >= LCD_W) x2 = LCD_W - 1;
    if (y2 >= LCD_H) y2 = LCD_H - 1;
    if (x1 >= LCD_W || y1 >= LCD_H || x1 > x2 || y1 > y2) return;
    n = (uint32_t)(x2 - x1 + 1) * (y2 - y1 + 1);

    LCD_SetWindow(x1, y1, x2, y2);
    LCD_CS(0); LCD_DC(1);
    while (n--) {
        LCD_SPI_Wr((uint8_t)(color >> 8));
        LCD_SPI_Wr((uint8_t)(color & 0xFF));
    }
    LCD_CS(1);
}

/* ---------------- 画线 (Bresenham算法) ---------------- */
/*------------------------------------------------------
 * LCD_DrawLine - 画直线（Bresenham 整数算法）
 *
 * 全程整数加减、无浮点、无除法，每个点调一次 LCD_DrawPoint()——慢，但
 * 只用于边框/圆角/状态带分隔线这类小面积场景。四象限都能画（sx/sy 带符号）。
 *------------------------------------------------------*/
void LCD_DrawLine(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    int16_t dx = (x2 > x1) ? (int16_t)(x2 - x1) : (int16_t)(x1 - x2);
    int16_t dy = (y2 > y1) ? (int16_t)(y2 - y1) : (int16_t)(y1 - y2);
    int16_t sx = (x1 < x2) ? 1 : -1;
    int16_t sy = (y1 < y2) ? 1 : -1;
    int16_t err = dx - dy;
    int16_t e2;

    for (;;) {
        LCD_DrawPoint(x1, y1, color);
        if (x1 == x2 && y1 == y2) break;
        e2 = (int16_t)(err * 2);
        if (e2 > -dy) { err -= dy; x1 = (int16_t)(x1 + sx); }
        if (e2 <  dx) { err += dx; y1 = (int16_t)(y1 + sy); }
    }
}

/* ---------------- 画矩形框 ---------------- */
/*------------------------------------------------------
 * LCD_DrawRect - 画矩形边框（四条 LCD_DrawLine）
 *
 * 只画边、不填内部；需要填色请先用 LCD_Fill()。
 * 四条边首尾相接，所以四个角会被画两次（多 4 个像素，肉眼无感）。
 *------------------------------------------------------*/
void LCD_DrawRect(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    LCD_DrawLine(x1, y1, x2, y1, color);
    LCD_DrawLine(x2, y1, x2, y2, color);
    LCD_DrawLine(x2, y2, x1, y2, color);
    LCD_DrawLine(x1, y2, x1, y1, color);
}

/* ---------------- 画圆 (中点画圆法) ---------------- */
/*------------------------------------------------------
 * LCD_DrawCircle - 画圆（中点画圆法，八对称逐点落笔）
 *
 * 只算 1/8 圆弧，其余 7 份靠对称点复制，所以循环次数只有半径量级。
 * 每点都走 LCD_DrawPoint()（开窗+翻 CS），因此只适合小图形。
 *------------------------------------------------------*/
void LCD_DrawCircle(uint16_t x0, uint16_t y0, uint16_t r, uint16_t color)
{
    int32_t f = 1 - r;
    int32_t ddx = 1;
    int32_t ddy = -2 * (int32_t)r;
    int32_t x = 0, y = r;

    while (x <= y) {
        LCD_DrawPoint((uint16_t)(x0 + x), (uint16_t)(y0 + y), color);
        LCD_DrawPoint((uint16_t)(x0 - x), (uint16_t)(y0 + y), color);
        LCD_DrawPoint((uint16_t)(x0 + x), (uint16_t)(y0 - y), color);
        LCD_DrawPoint((uint16_t)(x0 - x), (uint16_t)(y0 - y), color);
        LCD_DrawPoint((uint16_t)(x0 + y), (uint16_t)(y0 + x), color);
        LCD_DrawPoint((uint16_t)(x0 - y), (uint16_t)(y0 + x), color);
        LCD_DrawPoint((uint16_t)(x0 + y), (uint16_t)(y0 - x), color);
        LCD_DrawPoint((uint16_t)(x0 - y), (uint16_t)(y0 - x), color);
        if (f <= 0) { f += ddx; ddx += 2; x++; }
        else        { f += ddx + ddy; ddx += 2; ddy += 2; x++; y--; }
    }
}

/* ---------------- 显示单个字符 (5x7字库, 列扫描, bit0在上) ---------------- */
/* size: 1=6x8原始, 2=12x16放大2倍 */
/*------------------------------------------------------
 * LCD_ShowChar - 显示一个 ASCII 字符（5x7 点阵，可放大 2 倍）
 *
 * 先把整字展开成像素放进栈上 buf[6*8*2*2]（最大 384 字节），再开一次窗
 * 连续写出去——比逐点画快得多，也是"一个字符一次 SPI 事务"的做法。
 * 字模按列存（font.c 里每字符 5 字节，bit0 在最上），这里按行扫描重组；
 * 右边补 1 列背景色当字间距。超出 ' '..'~' 的字符统一显示 '?'。
 *------------------------------------------------------*/
void LCD_ShowChar(uint16_t x, uint16_t y, char ch, uint16_t fc, uint16_t bc, uint8_t size)
{
    uint8_t  s = (size >= 2) ? 2 : 1;
    uint8_t  row, col, k, t;
    uint16_t i = 0;
    uint16_t buf[6 * 8 * 2 * 2];
    uint16_t len = (uint16_t)(6 * s) * (8 * s);
    const uint8_t *f;

    if (ch < ' ' || ch > '~') ch = '?';
    f = &ASCII5x7[(ch - ' ') * 5];

    /* 先构造像素缓冲区 (按行扫描) */
    for (row = 0; row < 8; row++) {
        for (k = 0; k < s; k++) {
            for (col = 0; col < 5; col++) {
                uint16_t c = ((f[col] >> row) & 0x01) ? fc : bc;
                for (t = 0; t < s; t++) buf[i++] = c;
            }
            for (t = 0; t < s; t++) buf[i++] = bc;  /* 字符间距1列 */
        }
    }

    /* 连续写入像素 (CS保持低电平写完整个字符) */
    LCD_SetWindow(x, y, (uint16_t)(x + 6 * s - 1), (uint16_t)(y + 8 * s - 1));
    LCD_CS(0); LCD_DC(1);
    for (i = 0; i < len; i++) {
        LCD_SPI_Wr((uint8_t)(buf[i] >> 8));
        LCD_SPI_Wr((uint8_t)(buf[i] & 0xFF));
    }
    LCD_CS(1);
}

/* ---------------- 显示字符串 ---------------- */
/*------------------------------------------------------
 * LCD_ShowString - 显示纯 ASCII 字符串（等宽步进）
 *
 * 每个字符宽度固定 6（size=1）或 12（size=2），逐字符调用 LCD_ShowChar()。
 * 含中文的串请用 LCD_ShowStringCN()，否则 GBK 双字节会被拆成两个乱码字符。
 *------------------------------------------------------*/
void LCD_ShowString(uint16_t x, uint16_t y, const char *s, uint16_t fc, uint16_t bc, uint8_t size)
{
    uint8_t w = (size >= 2) ? 12 : 6;
    while (*s) {
        LCD_ShowChar(x, y, *s, fc, bc, size);
        x = (uint16_t)(x + w);
        s++;
    }
}

/* ---------------- show 16x16 Chinese (GBK) ---------------- */
#include "hzfont.h"
/*------------------------------------------------------
 * LCD_ShowCharCN - 显示一个 16x16 GBK 汉字
 *
 * 用 HZ_Lookup(gbk) 在字库里查点阵（查不到就退化成 '?'），把 32 字节
 * 逐位展开进栈上的 buf[16*16]（512 字节），然后：
 *   size=1：开 16x16 窗口，直接连写 256 个像素
 *   size=2：开 32x32 窗口，逐行把每个像素重复 2x2 写出去
 * ——放大 2 倍时刻意不建 2KB 的 32x32 缓冲，而是按行重复写，这就是
 * "大缓冲不上栈"的具体做法（也是 ui 任务 4KB 栈能撑住的原因）。
 *------------------------------------------------------*/
void LCD_ShowCharCN(uint16_t x, uint16_t y, uint16_t gbk, uint16_t fc, uint16_t bc, uint8_t size)
{
    const uint8_t *bits = HZ_Lookup(gbk);
    uint8_t row, col, bit, t;
    uint16_t buf[16 * 16];   /* 256 uint16_t = 512 bytes, safe on stack */
    uint16_t i = 0;
    uint8_t s = (size >= 2) ? 2 : 1;

    if (!bits) {  /* fallback: show ? */
        LCD_ShowChar(x, y, '?', fc, bc, size);
        return;
    }

    /* build pixel buffer (no scaling, 16x16) */
    for (row = 0; row < 16; row++) {
        for (col = 0; col < 2; col++) {
            uint8_t byte = bits[row * 2 + col];
            for (bit = 0; bit < 8; bit++) {
                buf[i++] = ((byte << bit) & 0x80) ? fc : bc;
            }
        }
    }

    if (s == 1) {
        /* 1:1 scale, send directly */
        LCD_SetWindow(x, y, (uint16_t)(x + 15), (uint16_t)(y + 15));
        LCD_CS(0); LCD_DC(1);
        for (i = 0; i < 256; i++) {
            LCD_SPI_Wr((uint8_t)(buf[i] >> 8));
            LCD_SPI_Wr((uint8_t)(buf[i] & 0xFF));
        }
        LCD_CS(1);
    } else {
        /* 2x scale: each pixel repeated 2x2. buf2x needs 32*32=1024 uint16_t = 2KB.
           Use row-by-row to avoid large stack buffer. */
        LCD_SetWindow(x, y, (uint16_t)(x + 31), (uint16_t)(y + 31));
        LCD_CS(0); LCD_DC(1);
        for (row = 0; row < 16; row++) {
            for (t = 0; t < 2; t++) {  /* vertical: repeat each row twice */
                for (col = 0; col < 16; col++) {
                    uint16_t c = buf[row * 16 + col];
                    LCD_SPI_Wr((uint8_t)(c >> 8));      /* pixel 1 */
                    LCD_SPI_Wr((uint8_t)(c & 0xFF));
                    LCD_SPI_Wr((uint8_t)(c >> 8));      /* pixel 2 */
                    LCD_SPI_Wr((uint8_t)(c & 0xFF));
                }
            }
        }
        LCD_CS(1);
    }
}

/* ---------------- show mixed GBK/ASCII string ---------------- */
/* Chinese glyphs are ALWAYS 16x16 (baseline aligned to 16px).
   size=1: ASCII 6x8;  size=2: ASCII 12x16. All glyphs share the same
   16px line height at size=2, so digits and Chinese text stay aligned. */
/*------------------------------------------------------
 * LCD_ShowStringCN - 显示 GBK/ASCII 混排字符串（行高统一 16px）
 *
 * 首字节 0x81..0xFE 且续字节 >= 0x40 时按双字节 GBK 处理：交给
 * LCD_ShowCharCN() 画 16x16 汉字，x 前进 16；否则按单字节 ASCII 画，
 * x 前进 6 或 12。汉字永远是 16x16（不随 size 放大），只有 ASCII 变高，
 * 这样 size=2 时数字和中文基线仍然对齐——界面里所有"中文+数字"混排都靠它。
 *------------------------------------------------------*/
void LCD_ShowStringCN(uint16_t x, uint16_t y, const char *s, uint16_t fc, uint16_t bc, uint8_t size)
{
    uint8_t aw = (size >= 2) ? 12 : 6;
    while (*s) {
        uint8_t b = (uint8_t)*s;
        if (b >= 0x81 && b <= 0xFE && (uint8_t)(*(s+1)) >= 0x40) {
            /* GBK double-byte: always 16x16, vertically centred to the
               ASCII line height */
            uint16_t gbk = ((uint16_t)b << 8) | (uint8_t)(*(s+1));
            LCD_ShowCharCN(x, y, gbk, fc, bc, 1);
            x = (uint16_t)(x + 16);
            s += 2;
        } else {
            /* ASCII */
            LCD_ShowChar(x, y, (char)b, fc, bc, size);
            x = (uint16_t)(x + aw);
            s++;
        }
    }
}

/* Pixel width a mixed string would occupy (16 per GBK char, 6/12 ASCII). */
/*------------------------------------------------------
 * LCD_StringCN_Width - 预算混排字符串的像素宽度（不画）
 *
 * 规则必须与 LCD_ShowStringCN() 完全一致：GBK 字 16 宽、ASCII 6/12 宽。
 * 按钮居中（Button_t/Btn_Render）就是靠它先算宽度再反推起始 x。
 *------------------------------------------------------*/
uint16_t LCD_StringCN_Width(const char *s, uint8_t size)
{
    uint16_t w = 0;
    uint8_t aw = (size >= 2) ? 12 : 6;
    while (*s) {
        uint8_t b = (uint8_t)*s;
        if (b >= 0x81 && b <= 0xFE && (uint8_t)(*(s+1)) >= 0x40) {
            w = (uint16_t)(w + 16);
            s += 2;
        } else {
            w = (uint16_t)(w + aw);
            s++;
        }
    }
    return w;
}

/* ================= UI polish helpers ================= */

/* Integer square root, used by the rounded-rectangle corner math. */
/*------------------------------------------------------
 * isqrt16 - 整数平方根（逐位逼近法，无浮点、无除法）
 *
 * 只服务于圆角矩形的弦长计算：dx = sqrt(r^2 - dy^2)。用整数算法是为了
 * 不引入 libm（省 Flash、也避免 FPU 上下文在中断/任务间切换的开销）。
 *------------------------------------------------------*/
static uint16_t isqrt16(uint32_t v)
{
    uint32_t x = 0, b = 0x8000;
    while (b) {
        uint32_t t = x | b;
        if (t * t <= v) x = t;
        b >>= 1;
    }
    return (uint16_t)x;
}

/* One 90-degree outline arc centred at (cx,cy); quadrant chosen by qx/qy. */
/*------------------------------------------------------
 * corner_arc - 画一个 90 度圆弧（圆心 + 象限由 qx/qy 的符号决定）
 *
 * 中点画圆法的单象限版本：每步算出 (x,y) 后用 qx/qy 映射到目标象限，
 * 所以同一份代码能画四个角。只描边，不填充（填充由 LCD_FillRound 负责）。
 *------------------------------------------------------*/
static void corner_arc(int32_t cx, int32_t cy, int32_t r, int32_t qx, int32_t qy, uint16_t color)
{
    int32_t x = 0, y = r, f = 1 - r;
    while (x <= y) {
        LCD_DrawPoint((uint16_t)(cx + qx * x), (uint16_t)(cy + qy * y), color);
        LCD_DrawPoint((uint16_t)(cx + qx * y), (uint16_t)(cy + qy * x), color);
        if (f <= 0) { f += 2 * x + 3; x++; }
        else        { f += 2 * (x - y) + 5; x++; y--; }
    }
}

/* Filled rounded rectangle: full-width middle bands plus four corner rows
   whose horizontal span is shortened by the circle chord. */
/*------------------------------------------------------
 * LCD_FillRound - 填充圆角矩形（卡片的底色）
 *
 * 半径先夹到不超过短边一半；r == 0 直接退化成普通矩形填充。
 * 画法分两步，避免逐像素判断：
 *   1) 先填"去掉四角"的十字区域（中间整条横带 + 中间整条竖带）
 *   2) 再逐行算圆弦长 dx = sqrt(r^2 - dy^2)，只填 [x1+r-dx, x2-r+dx] 这一段
 * ——每行只调 2 次 LCD_Fill，所以圆角卡片的绘制速度接近普通矩形。
 *------------------------------------------------------*/
void LCD_FillRound(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t r, uint16_t color)
{
    int32_t i, dy, dx;

    if (r > (uint16_t)((x2 - x1 + 1) / 2)) r = (uint16_t)((x2 - x1 + 1) / 2);
    if (r > (uint16_t)((y2 - y1 + 1) / 2)) r = (uint16_t)((y2 - y1 + 1) / 2);
    if (r == 0) { LCD_Fill(x1, y1, x2, y2, color); return; }

    LCD_Fill(x1, (uint16_t)(y1 + r), x2, (uint16_t)(y2 - r), color);
    LCD_Fill((uint16_t)(x1 + r), y1, (uint16_t)(x2 - r), y2, color);

    for (i = 0; i < (int32_t)r; i++) {
        dy = (int32_t)r - i;
        dx = (int32_t)isqrt16((uint32_t)((int32_t)r * (int32_t)r - dy * dy));
        LCD_Fill((uint16_t)(x1 + r - dx), (uint16_t)(y1 + i),
                 (uint16_t)(x2 - r + dx), (uint16_t)(y1 + i), color);
        LCD_Fill((uint16_t)(x1 + r - dx), (uint16_t)(y2 - i),
                 (uint16_t)(x2 - r + dx), (uint16_t)(y2 - i), color);
    }
}

/* Rounded rectangle outline: four straight edges plus four quarter arcs. */
/*------------------------------------------------------
 * LCD_DrawRoundRect - 圆角矩形边框（卡片的描边）
 *
 * 四条直边（把两端各让出半径 r）+ 四个角的 1/4 圆弧。半径同样先夹紧，
 * r == 0 时退化成 LCD_DrawRect()。
 *------------------------------------------------------*/
void LCD_DrawRoundRect(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t r, uint16_t color)
{
    if (r > (uint16_t)((x2 - x1 + 1) / 2)) r = (uint16_t)((x2 - x1 + 1) / 2);
    if (r > (uint16_t)((y2 - y1 + 1) / 2)) r = (uint16_t)((y2 - y1 + 1) / 2);
    if (r == 0) { LCD_DrawRect(x1, y1, x2, y2, color); return; }

    LCD_DrawLine((uint16_t)(x1 + r), y1, (uint16_t)(x2 - r), y1, color);
    LCD_DrawLine((uint16_t)(x1 + r), y2, (uint16_t)(x2 - r), y2, color);
    LCD_DrawLine(x1, (uint16_t)(y1 + r), x1, (uint16_t)(y2 - r), color);
    LCD_DrawLine(x2, (uint16_t)(y1 + r), x2, (uint16_t)(y2 - r), color);
    corner_arc((int32_t)x1 + r, (int32_t)y1 + r, (int32_t)r, -1, -1, color);
    corner_arc((int32_t)x2 - r, (int32_t)y1 + r, (int32_t)r,  1, -1, color);
    corner_arc((int32_t)x1 + r, (int32_t)y2 - r, (int32_t)r, -1,  1, color);
    corner_arc((int32_t)x2 - r, (int32_t)y2 - r, (int32_t)r,  1,  1, color);
}

/* Vertical RGB565 gradient, interpolated per scan line. */
void LCD_FillGradV(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t c1, uint16_t c2)
{
    int32_t h = (int32_t)y2 - (int32_t)y1;
    int32_t y;
    int32_t r1, g1, b1, r2, g2, b2;

    if (h <= 0) { LCD_Fill(x1, y1, x2, y2, c1); return; }
    r1 = (c1 >> 11) & 0x1F; g1 = (c1 >> 5) & 0x3F; b1 = c1 & 0x1F;
    r2 = (c2 >> 11) & 0x1F; g2 = (c2 >> 5) & 0x3F; b2 = c2 & 0x1F;
    for (y = 0; y <= h; y++) {
        uint16_t r = (uint16_t)(r1 + (r2 - r1) * y / h);
        uint16_t g = (uint16_t)(g1 + (g2 - g1) * y / h);
        uint16_t b = (uint16_t)(b1 + (b2 - b1) * y / h);
        LCD_Fill(x1, (uint16_t)(y1 + y), x2, (uint16_t)(y1 + y),
                 (uint16_t)((r << 11) | (g << 5) | b));
    }
}

/*------------------------------------------------------
 * LCD_ShowCharBig - 放大显示一个 ASCII 字符（scale 1..8 倍）
 *
 * 与 LCD_ShowChar 的区别：只按"一行点阵"构造 buf[6*8]，再把这行竖向重复
 * scale 次推出去，所以无论放大多少倍，栈开销都固定 48 个 uint16_t。
 * 温度那种大字（scale=4/5）就是靠它，避免为了放大而开 8 倍大的缓冲。
 *------------------------------------------------------*/
void LCD_ShowCharBig(uint16_t x, uint16_t y, char ch, uint16_t fc, uint16_t bc, uint8_t scale)
{
    uint8_t row, col, k, t;
    uint16_t buf[6 * 8];
    uint16_t n;
    const uint8_t *f;

    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    if (ch < ' ' || ch > '~') ch = '?';
    f = &ASCII5x7[(ch - ' ') * 5];

    LCD_SetWindow(x, y, (uint16_t)(x + 6 * scale - 1), (uint16_t)(y + 8 * scale - 1));
    LCD_CS(0); LCD_DC(1);
    for (row = 0; row < 8; row++) {
        n = 0;
        for (col = 0; col < 5; col++) {
            uint16_t c = ((f[col] >> row) & 0x01) ? fc : bc;
            for (t = 0; t < scale; t++) buf[n++] = c;
        }
        for (t = 0; t < scale; t++) buf[n++] = bc;   /* inter-character gap */
        for (k = 0; k < scale; k++) {                /* vertical magnification */
            for (t = 0; t < n; t++) {
                LCD_SPI_Wr((uint8_t)(buf[t] >> 8));
                LCD_SPI_Wr((uint8_t)(buf[t] & 0xFF));
            }
        }
    }
    LCD_CS(1);
}

/*------------------------------------------------------
 * LCD_ShowStringBig - 放大显示一整串 ASCII（等宽步进 6*scale）
 *
 * 逐字符调用 LCD_ShowCharBig；只能显示 ASCII，中文温度/日期这类
 * 走 LCD_ShowStringCN。时钟卡的 "HH:MM" 与天气卡的温度都用它。
 *------------------------------------------------------*/
void LCD_ShowStringBig(uint16_t x, uint16_t y, const char *s, uint16_t fc, uint16_t bc, uint8_t scale)
{
    if (scale < 1) scale = 1;
    while (*s) {
        LCD_ShowCharBig(x, y, *s, fc, bc, scale);
        x = (uint16_t)(x + 6 * scale);
        s++;
    }
}

