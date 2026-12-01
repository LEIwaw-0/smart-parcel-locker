/**
  ******************************************************************************
  * @file    usart.c  (shared library, restored)
  * @brief   USART1 debug console for STM32F407: PA9(TX)/PA10(RX), 8N1
  *          - printf retarget via fputc
  *          - RXNE interrupt: received data is DISCARDED (no echo,
  *            keeps serial terminal clean)
  *          - raw output layer for the FreeRTOS fault hooks (see usart.h)
  ******************************************************************************
  */
#include "usart.h"
#include "FreeRTOS.h"      /* 只为 fputc 的日志互斥量 */
#include "semphr.h"
#include "task.h"          /* xTaskGetSchedulerState */

static SemaphoreHandle_t s_log_mtx   = NULL;   /* printf 串行化 */
static uint8_t           s_uart_ready = 0;     /* raw 输出层就绪标志 */
static uint8_t           s_in_line    = 0;     /* 1 = 行首前缀已打、本行还没遇到 '\n' */
static uint8_t           s_line_lock  = 0;     /* 1 = 本行确实持着 s_log_mtx */

/* ===================== printf retarget =====================
 * 原来是"字符级"取锁：一个字符只占 87us，锁一放别的任务立刻插进来，
 * 于是日志里出现 "[DIAG] heap free=15664 lock [ESP] TX: AT+CIPSEND=47"
 * 这种半行被插断。现在改成**行级**：一行的第一个字符取锁，'\n' 才放。
 *
 * **取锁必须 portMAX_DELAY，不许留超时退路。** 曾经写"超时 50ms 就无锁照打"，
 * 结果那条退路自己把行状态搞坏：插进来的任务的 '\n' 会清零 s_in_line，
 * 原持锁任务打下一个字符时以为行已结束，去取自己已持有的非递归互斥量，
 * 阻塞到超时 —— 一行被拉长到 830ms，而且前缀插在行中间。
 * 无超时则"只有持锁者在行内"这个不变量成立，s_in_line 等价于持锁者私有。
 * 低优先级任务持锁时靠互斥量的优先级继承推进，不会饿死高优先级。
 *
 * 代价：任何 printf 少了 '\n' 就会把日志永久锁死。已核对全部拼装式行
 * （main.c 的 CSR/SCAN、lock.c、app_voice.c 的 LD3320）都以 "\r\n" 收尾。
 *
 * 另外每行行首自动插 "[<毫秒>|<任务名>] "，190 处 printf 一处都不用改。
 * 毫秒来自 1000Hz 的 tick；调度器启动前记 0、任务名记 boot。
 * ============================================================ */
/*------------------------------------------------------
 * fputc - printf 重定向到 USART1（armcc / newlib 都走这里）
 *
 * 行原子 + 行首前缀。前缀走 Usart1_Raw* 而不是递归调 fputc，否则会自己插自己。
 * 等的是 TC 而不是 TXE（在 RawPutc 里）：确保字符真的移出去。
 *------------------------------------------------------*/
int fputc(int ch, FILE *f)
{
    if (!s_in_line)
    {
        uint8_t running = (s_log_mtx != NULL) &&
                          (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
        if (running)
        {
            xSemaphoreTake(s_log_mtx, portMAX_DELAY);
            s_line_lock = 1;
        }

        Usart1_RawPutc('[');
        Usart1_RawPutDec(running ? (uint32_t)xTaskGetTickCount() : 0u);
        Usart1_RawPutc('|');
        Usart1_RawPuts(running ? pcTaskGetName(NULL) : "boot");
        Usart1_RawPuts("] ");
        s_in_line = 1;
    }

    Usart1_RawPutc((char)ch);

    if (ch == '\n')
    {
        s_in_line = 0;
        if (s_line_lock)
        {
            s_line_lock = 0;
            xSemaphoreGive(s_log_mtx);
        }
    }
    return ch;
}

/* ===================== USART1 init ===================== */
/*------------------------------------------------------
 * Usart1_Init - 调试串口初始化（PA9 TX / PA10 RX，8N1）
 *
 * 除了常规的时钟/复用/参数配置，有三件事值得注意：
 *   1) 打开 RXNE 中断，但 ISR 只读 DR 丢弃——回声会把日志刷花
 *   2) NVIC 抢占优先级固定 6：FreeRTOS 下分组必须是 Group_4，数值越小
 *      优先级越高；只有 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5)
 *      的中断才允许调 FromISR 版本的内核 API
 *   3) 顺手建好日志互斥量 s_log_mtx（调度器启动前建，之后 fputc 才用它）
 *
 * s_uart_ready 放在最后一行置位：在它之前，任何 raw 输出都安全丢弃。
 *------------------------------------------------------*/
void Usart1_Init(uint32_t baud)
{
    GPIO_InitTypeDef  GPIO_InitStructure;
    USART_InitTypeDef USART_InitStructure;
    NVIC_InitTypeDef  NVIC_InitStructure;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);

    /* PA9(TX)/PA10(RX): AF, push-pull */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_9 | GPIO_Pin_10;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_100MHz;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    GPIO_PinAFConfig(GPIOA, GPIO_PinSource9,  GPIO_AF_USART1);
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource10, GPIO_AF_USART1);

    /* 8N1, duplex */
    USART_InitStructure.USART_BaudRate           = baud;
    USART_InitStructure.USART_WordLength         = USART_WordLength_8b;
    USART_InitStructure.USART_StopBits           = USART_StopBits_1;
    USART_InitStructure.USART_Parity             = USART_Parity_No;
    USART_InitStructure.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStructure.USART_Mode               = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART1, &USART_InitStructure);

    /* RXNE interrupt: ISR drains DR and discards (no echo noise) */
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    /* FreeRTOS 接入后 NVIC 分组必须是 Group_4（4 位全抢占），中断优先级
       数值即抢占优先级；低于 configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY=5
       的中断不允许调用 FromISR 版本的内核 API。这里统一用 6。 */
    NVIC_InitStructure.NVIC_IRQChannel                   = USART1_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 6;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority        = 0;
    NVIC_InitStructure.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    USART_Cmd(USART1, ENABLE);

    /* 日志互斥量：在调度器启动前建好，任务跑起来后 fputc 才用它 */
    if (s_log_mtx == NULL)
        s_log_mtx = xSemaphoreCreateMutex();

    s_uart_ready = 1;       /* ★ 放最后一行：此前任何 raw 输出都安全丢弃 */
}

/* ===================== USART1 IRQ: discard RX ===================== */
/*------------------------------------------------------
 * USART1_IRQHandler - 只负责"吃掉"收到的字节，防止 ORE 溢出
 *
 * 读 DR 即清 RXNE；溢出（ORE）时按 ST 手册要求先读 SR 再读 DR 清标志。
 * 调试口不需要收数据，所以这里不投队列、不调任何内核 API。
 *------------------------------------------------------*/
void USART1_IRQHandler(void)
{
    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        (void)USART_ReceiveData(USART1);    /* read DR clears RXNE, discard */
    }
    if (USART_GetITStatus(USART1, USART_IT_ORE) != RESET)
    {
        (void)USART1->SR;
        (void)USART1->DR;
    }
}

/* ===================== 裸输出层（给 hooks.c 用） =====================
 * 铁律：只允许出现"读标志位 + 写数据寄存器 + 循环"，绝不取锁、绝不调
 * 内核 API、绝不用堆。一旦这里变得"聪明"，整套故障诊断就废了。
 * ================================================================== */
/*------------------------------------------------------
 * Usart1_IsReady - 裸输出层是否可用（= Usart1_Init 已跑完）
 *
 * 给 hooks.c 这类不得信任内核的代码判断"现在能不能打日志"。
 *------------------------------------------------------*/
uint8_t Usart1_IsReady(void)
{
    return s_uart_ready;
}

/*------------------------------------------------------
 * Usart1_RawPutc - 裸输出单个字符（给故障钩子用）
 *
 * 铁律：只做"读标志位 + 写 DR + 循环"，不取锁、不调内核 API、不碰堆。
 * 因为它会在断言 / 栈溢出 / HardFault 上下文里被调用，那里没有任何
 * 内核服务值得信任。未初始化时直接丢弃，绝不死等一个没配好的外设。
 *------------------------------------------------------*/
void Usart1_RawPutc(char c)
{
    if (s_uart_ready == 0) return;          /* 未初始化：丢弃，绝不死等一个没配好的外设 */
    while (USART_GetFlagStatus(USART1, USART_FLAG_TC) == RESET)
        ;
    USART_SendData(USART1, (uint8_t)c);
}

/*------------------------------------------------------
 * Usart1_RawPuts - 裸输出字符串，'\n' 自动补 '\r'
 *
 * 串口助手的换行依赖 CRLF，而故障日志里到处写的是 '\n'，所以在这里统一
 * 补齐；用 prev 记录上一个字符，避免把已有的 "\r\n" 变成 "\r\r\n"。
 *------------------------------------------------------*/
void Usart1_RawPuts(const char *s)
{
    char prev = '\0';
    if (s == NULL) return;
    if (s_uart_ready == 0) return;

    while (*s != '\0')
    {
        if ((*s == '\n') && (prev != '\r')) Usart1_RawPutc('\r');   /* 串口助手要 CRLF */
        Usart1_RawPutc(*s);
        prev = *s;
        s++;
    }
}

/*------------------------------------------------------
 * Usart1_RawPutHex32 - 裸输出 "0x" + 8 位大写十六进制
 *
 * 专为故障现场设计：CFSR / HFSR / MMFAR / BFAR / PC / LR 都是 32 位值，
 * 定宽打印才好在日志里逐位比对。
 *------------------------------------------------------*/
void Usart1_RawPutHex32(uint32_t v)
{
    static const char hexdig[] = "0123456789ABCDEF";
    int i;
    if (s_uart_ready == 0) return;

    Usart1_RawPutc('0');
    Usart1_RawPutc('x');
    for (i = 28; i >= 0; i -= 4) Usart1_RawPutc(hexdig[(v >> i) & 0x0Fu]);
}

/*------------------------------------------------------
 * Usart1_RawPutDec - 裸输出无符号十进制
 *
 * 用 char buf[10] 就地倒序（2^32-1 只占 10 位），不依赖 sprintf——
 * 在钩子里用 sprintf 会额外吃栈、还可能触发二次故障。
 * 堆水位、断言行号这些数字都从这里出来。
 *------------------------------------------------------*/
void Usart1_RawPutDec(uint32_t v)
{
    char buf[10];
    int  n = 0;
    if (s_uart_ready == 0) return;

    if (v == 0u) { Usart1_RawPutc('0'); return; }
    while ((v > 0u) && (n < (int)sizeof(buf)))
    {
        buf[n] = (char)('0' + (v % 10u));
        n++;
        v /= 10u;
    }
    while (n > 0) { n--; Usart1_RawPutc(buf[n]); }
}
