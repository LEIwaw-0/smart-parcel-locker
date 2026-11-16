/**
  ******************************************************************************
  * @file    syn6288.c
  * @brief   SYN6288 语音合成模块驱动 (STM32F407VE 侧, 串口版)
  *
  * 接线: STM32 PC10(UART4_TX) -> 模块 RXD
  *       模块 VCC->5V, GND->GND (与 STM32 共地)
  *       模块 TXD 可不接 (本驱动为 TX-only)
  * 协议参考: SYN6288 数据手册 + 厂家 STM32F405 例程
  ******************************************************************************
  */
#include "syn6288.h"
#include "delay.h"
#include <string.h>

/* ===================== 控制命令 (5字节定长, ECC 已预算) ===================== */
/* ECC = 0xFD ^ 0x00 ^ 0x02 ^ 命令码, 无取反 */
static const uint8_t SYN_StopCmd[]      = {0xFD, 0x00, 0x02, 0x02, 0xFD}; /* 停止合成 */
static const uint8_t SYN_SuspendCmd[]   = {0xFD, 0x00, 0x02, 0x03, 0xFC}; /* 暂停合成 */
static const uint8_t SYN_RecoverCmd[]   = {0xFD, 0x00, 0x02, 0x04, 0xFB}; /* 恢复合成 */
static const uint8_t SYN_StatusCmd[]    = {0xFD, 0x00, 0x02, 0x21, 0xDE}; /* 状态查询 */
static const uint8_t SYN_PowerDownCmd[] = {0xFD, 0x00, 0x02, 0x88, 0x77}; /* 进入掉电 */

#define SYN_MAX_TEXT  96   /* 单帧文本最大字节数 (含标签), 避免帧缓冲溢出 */

/* ===================== UART4 初始化: PC10 TX, 9600, 仅发送 ===================== */
/*------------------------------------------------------
 * SYN6288_Init - 初始化 UART4（PC10 TX-only，9600 8N1）
 *
 * 只配置 TX：本驱动是单向的（模块 TXD 不接），不读模块回传的状态。
 * 末尾 delay_ms(500) 是模块上电稳定时间，首条命令前必须等够。
 *------------------------------------------------------*/
void SYN6288_Init(void)
{
    GPIO_InitTypeDef  GPIO_InitStructure;
    USART_InitTypeDef USART_InitStructure;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_UART4, ENABLE);
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOC, ENABLE);

    /* 仅配置 PB10(TX), 不配置 PC11(RX), TX-only */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_10;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_Init(GPIOC, &GPIO_InitStructure);

    GPIO_PinAFConfig(GPIOC, GPIO_PinSource10, GPIO_AF_UART4);

    USART_InitStructure.USART_BaudRate            = 9600;
    USART_InitStructure.USART_WordLength          = USART_WordLength_8b;
    USART_InitStructure.USART_StopBits            = USART_StopBits_1;
    USART_InitStructure.USART_Parity              = USART_Parity_No;
    USART_InitStructure.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStructure.USART_Mode                = USART_Mode_Tx;   /* 仅发送 */
    USART_Init(UART4, &USART_InitStructure);

    USART_Cmd(UART4, ENABLE);

    /* 模块上电稳定: 首条命令前至少等 500ms */
    delay_ms(500);
}

/* ===================== 底层发送 ===================== */
/*------------------------------------------------------
 * SYN_SendBytes - 阻塞式整帧发送
 *
 * 逐字节等 TXE 再写 DR，最后再等 TC，保证移位寄存器里的字节真的发完了
 * （否则紧跟的 200ms 延时期间可能还有字节没出去）。
 * 无 DMA、无中断、无重试：模块是单向的，发不出去也无从得知，只能靠时序。
 *------------------------------------------------------*/
static void SYN_SendBytes(const uint8_t *buf, uint16_t len)
{
    uint16_t i;
    for (i = 0; i < len; i++)
    {
        while (USART_GetFlagStatus(UART4, USART_FLAG_TXE) == RESET)
            ;
        USART_SendData(UART4, buf[i]);
    }
    while (USART_GetFlagStatus(UART4, USART_FLAG_TC) == RESET)
        ;
}

/* ===================== 文本合成帧 =====================
 * 帧: [0xFD][0x00][len+3][0x01][0x01|Music<<4][文本...][ECC]
 * ECC = 0xFD ^ 0x00 ^ (len+3) ^ 0x01 ^ (0x01|Music<<4) ^ 每个文本字节
 */
/*------------------------------------------------------
 * SYN_FrameInfo - 组一帧"合成并播放"命令并发送（TTS 的唯一入口）
 *
 * 帧结构：FD 00 (len+3) 01 (0x01|music<<4) <GBK 文本> <ECC>
 *   - 文本截断到 SYN_MAX_TEXT(96) 字节，避免 frame[] 溢出
 *   - ECC = 从帧头到文本末尾逐字节异或，**不取反**（本芯片的约定）
 *   - frame[102] 在栈上；文本必须是 GBK（源码里用 \xXX 写死，不靠文件编码）
 *
 * 发完等 200ms：芯片要求命令间有最小间隔，连发会丢帧。
 * music = 0 时不放背景音乐，只读文本。
 *------------------------------------------------------*/
void SYN_FrameInfo(uint8_t music, const uint8_t *text)
{
    uint8_t  frame[SYN_MAX_TEXT + 6];
    uint16_t text_len;
    uint8_t  ecc = 0;
    uint16_t i;

    text_len = strlen((const char *)text);
    if (text_len > SYN_MAX_TEXT)
        text_len = SYN_MAX_TEXT;

    frame[0] = 0xFD;                       /* 帧头 */
    frame[1] = 0x00;                       /* 数据区长度高字节 */
    frame[2] = (uint8_t)(text_len + 3);    /* 数据区长度低字节 */
    frame[3] = 0x01;                       /* 命令: 合成并播放 */
    frame[4] = (uint8_t)(0x01 | (music << 4)); /* 参数: GBK编码 + 背景音乐 */

    memcpy(&frame[5], text, text_len);     /* 文本内容 */

    for (i = 0; i < 5 + text_len; i++)     /* 异或校验: 从帧头到文本末尾 */
        ecc ^= frame[i];
    frame[5 + text_len] = ecc;             /* 校验字节 (无取反) */

    SYN_SendBytes(frame, 5 + text_len + 1);

    delay_ms(200);                         /* 命令间最小间隔 */
}

/* ===================== 控制命令 ===================== */
/*------------------------------------------------------
 * SYN_SendCmd - 发送一条定长控制命令（5 字节，ECC 已预算在表里）
 *
 * 与文本帧共用同一条节流规则（发完等 200ms），避免命令把合成帧冲掉。
 *------------------------------------------------------*/
void SYN_SendCmd(const uint8_t *cmd, uint8_t len)
{
    SYN_SendBytes(cmd, len);
    delay_ms(200);
}

/* 以下五个是控制命令的一行包装：都只是 SYN_SendCmd(表项, 5) */

/* SYN_Stop - 立即停止当前合成（新提示音抢占旧播报时用） */
void SYN_Stop(void)        { SYN_SendCmd(SYN_StopCmd,      sizeof(SYN_StopCmd)); }
/* SYN_Suspend - 暂停合成，可用 SYN_Recover 从暂停点继续 */
void SYN_Suspend(void)     { SYN_SendCmd(SYN_SuspendCmd,   sizeof(SYN_SuspendCmd)); }
/* SYN_Recover - 从暂停点恢复合成 */
void SYN_Recover(void)     { SYN_SendCmd(SYN_RecoverCmd,   sizeof(SYN_RecoverCmd)); }
/* SYN_QueryStatus - 查询模块状态（本工程 TX-only，回了也收不到，仅留作调试） */
void SYN_QueryStatus(void) { SYN_SendCmd(SYN_StatusCmd,    sizeof(SYN_StatusCmd)); }
/* SYN_PowerDown - 模块进入掉电（省电），本工程实际未调用 */
void SYN_PowerDown(void)   { SYN_SendCmd(SYN_PowerDownCmd, sizeof(SYN_PowerDownCmd)); }
