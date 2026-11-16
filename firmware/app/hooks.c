/******************************************************
**  hooks.c - assert / stack overflow / heap exhaustion / hard fault
**
**  Why a file of its own: these four entries are called from inside the
**  kernel, at the exact moment when nothing else can be trusted.  So they
**  use only the USART1 raw layer (read a flag, write DR, loop) - no
**  printf, no mutex, no heap, no kernel object.  Everything they print
**  goes straight out of the UART, even if the scheduler never started.
**
**  vAssertCalled                 <- configASSERT (FreeRTOSConfig.h)
**  vApplicationStackOverflowHook <- configCHECK_FOR_STACK_OVERFLOW = 2
**  vApplicationMallocFailedHook  <- configUSE_MALLOC_FAILED_HOOK = 1
**  HardFault_Handler             <- startup file [WEAK] vector
******************************************************/
#include "hooks.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "task.h"

/* 由 main() 在 vTaskStartScheduler() 之前置 1 */
volatile uint8_t g_sched_started = 0;

static volatile uint8_t s_in_hook = 0;      /* 防重入：钩子里再触发钩子 */

/*------------------------------------------------------
 * 小工具
 *------------------------------------------------------*/
/*------------------------------------------------------
 * prvEnterHook - 钩子共用的进场动作：防重入 + 冻住现场
 *
 * 关中断后别的任务和中断都不能再改内存或堆，打印出来的数字才算"出事那
 * 一刻"的现场。若钩子里又触发钩子（打印本身把内核再踩一次），直接死循环，
 * 免得把串口刷爆、也免得在故障里再故障。
 *------------------------------------------------------*/
static void prvEnterHook(void)
{
    if (s_in_hook != 0)
    {
        /* 打印本身又把钩子触发了：再打只会把串口刷爆，直接停机 */
        for (;;) { }
    }
    s_in_hook = 1;
    portDISABLE_INTERRUPTS();       /* 冻住现场，不让别的任务继续改内存 */
}

/*------------------------------------------------------
 * prvPrintTaskName - 打印当前任务名，调度器没起来时给替代文案
 *
 * pcTaskGetName(NULL) 在调度器启动前调用是非法的，所以先用 g_sched_started
 * 挡一下（该标志由 App_RtosStart() 在 vTaskStartScheduler() 之前置 1）。
 *------------------------------------------------------*/
static void prvPrintTaskName(void)
{
    if (g_sched_started == 0)
    {
        Usart1_RawPuts("(scheduler not started)");
        return;
    }
    Usart1_RawPuts(pcTaskGetName(NULL));    /* NULL = 当前任务 */
}

/*------------------------------------------------------
 * prvPrintHeapStatus - 打印堆的当前余量与历史最低水位
 *
 * 前者是"现在还剩多少"，后者 min-ever 才是"曾经最紧到多少"——判断会不会
 * 耗尽要看后者。两个数字都直接来自 heap_4，不做任何包装。
 *------------------------------------------------------*/
static void prvPrintHeapStatus(void)
{
    Usart1_RawPuts("  free heap now : ");
    Usart1_RawPutDec((uint32_t)xPortGetFreeHeapSize());
    Usart1_RawPuts(" bytes (of ");
    Usart1_RawPutDec((uint32_t)configTOTAL_HEAP_SIZE);
    Usart1_RawPuts(")\n");

    Usart1_RawPuts("  min ever free : ");
    Usart1_RawPutDec((uint32_t)xPortGetMinimumEverFreeHeapSize());
    Usart1_RawPuts(" bytes   <- lowest water mark ever\n");
}

/*------------------------------------------------------
 * vAssertCalled - configASSERT(x) 不成立时被调用（文件 : 行号 + 任务 + 堆）
 *
 * 能在临界区里、甚至在调度器启动前被安全调用：只用裸串口 + 死循环，
 * 不取锁、不调内核 API、不碰堆。打印完立刻停机，保住第一现场——
 * 断言之后继续跑，往往比直接挂掉更难查。
 *------------------------------------------------------*/
void vAssertCalled(const char *pcFile, unsigned long ulLine)
{
    prvEnterHook();

    Usart1_RawPuts("\n");
    Usart1_RawPuts("======== ASSERT FAILED ========\n");
    Usart1_RawPuts("  file : ");
    Usart1_RawPuts((pcFile != NULL) ? pcFile : "(null)");
    Usart1_RawPuts("\n  line : ");
    Usart1_RawPutDec((uint32_t)ulLine);
    Usart1_RawPuts("\n  task : ");
    prvPrintTaskName();
    Usart1_RawPuts("\n");
    prvPrintHeapStatus();
    Usart1_RawPuts("  next : open that file, jump to that line, read the condition\n");
    Usart1_RawPuts("===============================\n");

    for (;;) { }
}

/*------------------------------------------------------
 * vApplicationStackOverflowHook - 栈溢出钩子（检测方法 2：0xA5 哨兵）
 *
 * 触发时机不是溢出那一刻，而是该任务下一次被切换出去时，
 * vTaskSwitchContext() 检查栈底 4 个字是否仍全是 0xA5A5A5A5。
 * 两个推论：① 必须真的发生过一次任务切换才会响；② 只要"曾经"写穿过
 * 就一定能抓到（这也是选方法 2 而不是方法 1 的原因）。
 * 处置办法已经打印在日志里：把 app_rtos.c 里该任务的栈加大，再复测高水位。
 *------------------------------------------------------*/
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;

    prvEnterHook();

    Usart1_RawPuts("\n");
    Usart1_RawPuts("===== STACK OVERFLOW =====\n");
    Usart1_RawPuts("  task : ");
    Usart1_RawPuts((pcTaskName != NULL) ? pcTaskName : "(null)");
    Usart1_RawPuts("\n");
    Usart1_RawPuts("  why  : the 4 guard words at the BOTTOM of this task stack\n");
    Usart1_RawPuts("         are no longer 0xA5A5A5A5\n");
    Usart1_RawPuts("  next : raise that task's stack in app_rtos.c (xTaskCreate depth)\n");
    Usart1_RawPuts("==========================\n");

    for (;;) { }
}

/*------------------------------------------------------
 * vApplicationMallocFailedHook - heap_4 分配失败（堆耗尽）
 *
 * 由 pvPortMalloc() 在 xTaskResumeAll() 之后回调，此刻调度器仍正常运行，
 * 所以可以放心读任务名、读堆水位。
 * 不开这个钩子的话，表现是"某个任务悄悄不干活了"——既不崩溃也不报错，
 * 是这套系统里最难定位的失败模式之一。
 *------------------------------------------------------*/
void vApplicationMallocFailedHook(void)
{
    prvEnterHook();

    Usart1_RawPuts("\n");
    Usart1_RawPuts("===== MALLOC FAILED =====\n");
    Usart1_RawPuts("  task : ");
    prvPrintTaskName();
    Usart1_RawPuts("\n");
    prvPrintHeapStatus();
    Usart1_RawPuts("  why  : heap_4 found no free block big enough for the request\n");
    Usart1_RawPuts("  next : configTOTAL_HEAP_SIZE / a queue or stack is oversized\n");
    Usart1_RawPuts("=========================\n");

    for (;;) { }
}

/*------------------------------------------------------
 * 四、硬故障：把出错那一刻的 PC / LR 从异常栈帧里挖出来
 *
 * 为什么这段用 __asm 函数而不是普通 C 函数：
 *   异常进入时 CPU 已把 8 个字压到"出错时正在用的那个栈"上
 *       [低] R0 R1 R2 R3 R12 LR PC xPSR [高]
 *   要读到它必须先知道当时用的是 MSP 还是 PSP，也就是 EXC_RETURN
 *   （异常进入时被搬进 LR）的 bit2。普通 C 函数的序言会挪动 SP，
 *   此时 MRSEQ R0,MSP 拿到的已经不是异常栈帧首地址；__asm 函数不生成序言，
 *   进去时寄存器还是"原装"的。
 *   bit2: 0 = MSP（中断里出错）  1 = PSP（任务里出错）
 *
 * !! armcc 的嵌入式汇编器按本地代码页解释源文件，块内注释必须是纯 ASCII，
 *    中文说明只能写在这段 C 注释里，否则报 "error #7: unrecognized token"。!!
 *------------------------------------------------------*/
/*------------------------------------------------------
 * HardFault_Handler - 硬故障入口（汇编，替代启动文件里的 [WEAK] 版本）
 *
 * 异常进入时 CPU 已把 8 个字压到"出错时正在用的那个栈"上：
 *     [低] R0 R1 R2 R3 R12 LR PC xPSR [高]
 * 要读到它，先得知道当时用的是 MSP 还是 PSP——即 EXC_RETURN（异常进入时
 * 被搬进 LR）的 bit2：
 *     bit2 = 0 -> MSP（中断/handler 里出错）
 *     bit2 = 1 -> PSP（任务里出错）
 * 普通 C 函数的序言会挪动 SP，那时 MRSEQ 拿到的就不是异常栈帧首地址，
 * 所以这里必须写成 __asm 函数（不生成序言），只做"取栈帧指针 + 尾调用"，
 * 真正的解码全部交给 vHardFaultReport()。
 *------------------------------------------------------*/
__asm void HardFault_Handler(void)
{
    IMPORT  vHardFaultReport
    TST     LR, #4              ; bit2: 0 = MSP (fault in ISR), 1 = PSP (in task)
    ITE     EQ
    MRSEQ   R0, MSP
    MRSNE   R0, PSP
    MOV     R1, LR
    B       vHardFaultReport    ; tail call, never returns
}

/*------------------------------------------------------
 * vHardFaultReport - 解码并打印硬故障现场，然后原地停机
 *
 * 打印三组信息：
 *   1) 出错上下文：任务(PSP) 还是中断(MSP) + 当前任务名
 *   2) 异常栈帧 R0-R3/R12/LR/PC/xPSR —— PC 就是"炸掉的那条指令"，
 *      配合 map 文件/反汇编即可定位到函数与行号
 *   3) 故障状态 CFSR / HFSR / MMFAR / BFAR：
 *        CFSR[7:0]  = MMFSR（MPU/取指/入栈出栈类）
 *        CFSR[15:8] = BFSR （总线类，PRECISERR 时 BFAR 可信）
 *        CFSR[31:16]= UFSR （未定义指令/非对齐/除零等）
 *        HFSR.FORCED=1 表示故障是从上面三类"升级"过来的
 *        MMFAR/BFAR 只在 MMARVALID/BFARVALID 置位时才有意义
 * 即使开了 FPU 多压了 s0-s15+FPSCR（压在更低地址），pulFrame[0..7] 与
 * R0..xPSR 的对应关系不变。
 *------------------------------------------------------*/
void vHardFaultReport(uint32_t *pulFrame, uint32_t ulExcReturn)
{
    prvEnterHook();

    Usart1_RawPuts("\n");
    Usart1_RawPuts("========== HARD FAULT ==========\n");
    Usart1_RawPuts("  from : ");
    Usart1_RawPuts(((ulExcReturn & 0x4u) != 0u) ? "task (PSP)" : "handler/ISR (MSP)");
    Usart1_RawPuts("\n  task : ");
    prvPrintTaskName();
    Usart1_RawPuts("\n");

    /* 异常栈帧固定 8 个字且就在 SP 处；即使开了 FPU 多压了 s0-s15+FPSCR，
       那部分压在更低的地址，pulFrame[0..7] 与 R0..xPSR 的对应关系不变。 */
    Usart1_RawPuts("  --- exception stack frame ---\n");
    Usart1_RawPuts("  R0   = "); Usart1_RawPutHex32(pulFrame[0]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  R1   = "); Usart1_RawPutHex32(pulFrame[1]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  R2   = "); Usart1_RawPutHex32(pulFrame[2]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  R3   = "); Usart1_RawPutHex32(pulFrame[3]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  R12  = "); Usart1_RawPutHex32(pulFrame[4]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  LR   = "); Usart1_RawPutHex32(pulFrame[5]); Usart1_RawPuts("\n");
    Usart1_RawPuts("  PC   = "); Usart1_RawPutHex32(pulFrame[6]);
    Usart1_RawPuts("   <== the instruction that blew up\n");
    Usart1_RawPuts("  xPSR = "); Usart1_RawPutHex32(pulFrame[7]); Usart1_RawPuts("\n");

    Usart1_RawPuts("  --- fault status ---\n");
    Usart1_RawPuts("  CFSR  = "); Usart1_RawPutHex32(SCB->CFSR);  Usart1_RawPuts("\n");
    Usart1_RawPuts("  HFSR  = "); Usart1_RawPutHex32(SCB->HFSR);  Usart1_RawPuts("\n");
    Usart1_RawPuts("  MMFAR = "); Usart1_RawPutHex32(SCB->MMFAR); Usart1_RawPuts("\n");
    Usart1_RawPuts("  BFAR  = "); Usart1_RawPutHex32(SCB->BFAR);  Usart1_RawPuts("\n");
    Usart1_RawPuts("================================\n");

    for (;;) { }
}
