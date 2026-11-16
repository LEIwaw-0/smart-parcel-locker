/******************************************************
**  app_rtos.c - IPC objects, task creation, diagnostics.
**
**  Called once from main() after the peripheral bring-up, before
**  vTaskStartScheduler().  Two things happen here:
**
**    1. the queues and the LCD mutex are created (still single-threaded,
**       so this is the only moment they can be created without races)
**    2. the six worker tasks and the diagnostics task are created, and
**       the scheduler is started - main() never returns
**
**  Stack sizes are in words, not bytes (4KB ui = 1024).  The ui task is
**  the big one because it carries printf/sprintf chains, the Flash code
**  table and the whole LCD path.
******************************************************/
#include "app_rtos.h"
#include "app_ctx.h"
#include "hooks.h"
#include "usart.h"
#include "lock.h"
#include <stdio.h>

/* ---- the IPC objects ---- */
QueueHandle_t     q_ui    = NULL;
QueueHandle_t     q_link  = NULL;
QueueHandle_t     q_clock = NULL;
QueueHandle_t     q_door  = NULL;
SemaphoreHandle_t m_lcd   = NULL;

/* ---- read-only snapshots, see app_rtos.h ---- */
volatile uint8_t g_link_status = 0;
volatile uint8_t g_link_up     = 0;
volatile uint8_t g_link_fetch  = 0;
volatile uint8_t g_door_fb     = 0;
volatile uint8_t g_door_fb_ok  = 0;
volatile uint8_t g_lock_mask   = 0;
volatile uint8_t g_ui_screen   = 0;
volatile uint8_t g_chat_busy   = 0;
volatile uint8_t g_voice_seen  = 0;

/* ---- diagnostics: dropped event counters (a full queue is a design bug) ---- */
static uint32_t s_drop_ui   = 0;
static uint32_t s_drop_link = 0;
static uint32_t s_drop_door = 0;

/* ---- task table for the diag task's stack water marks ---- */
typedef struct {
    const char    *name;
    TaskHandle_t   handle;
    unsigned short stack_words;
} task_slot_t;

static task_slot_t s_slots[7];
static uint8_t     s_slot_n = 0;

/*------------------------------------------------------
 * App_Ms - 毫秒时基（取代旧超循环里的 loop_tick）
 *
 * configTICK_RATE_HZ = 1000，所以 1 tick 恰好 1ms，直接把节拍计数当毫秒
 * 返回；不查 RTC，也不依赖调度器是否在跑（没跑时计数停在 0）。
 *
 * 32 位计数约 49.7 天回绕，所以调用方一律写成有符号差值比较：
 *     (int32_t)(now - deadline) >= 0
 * 而不是 now > deadline。无锁、无阻塞，任务上下文可随意调用。
 *------------------------------------------------------*/
uint32_t App_Ms(void)
{
    return (uint32_t)xTaskGetTickCount();
}

/*------------------------------------------------------
 * Lcd_Lock - 取 LCD 绘制互斥量（m_lcd）
 *
 * LCD 有两个写者：ui 任务画主界面，clock 任务画时钟/天气卡片。必须互斥，
 * 否则画面撕裂、SPI 写入交错。用互斥量而不是二值信号量，是为了拿到
 * 优先级继承：clock(2) 持锁画卡片时，ui(5) 来抢锁不会被 touch(4)
 * 插队拖住（否则就是优先级反转）。
 *
 * 调度器还没启动时直接放行并返回 1：那时只有一条执行流，没人跟 UI 抢
 * 屏幕，而且 xSemaphoreTake 在启动前调用本身就是非法操作。
 *
 * 返回 1 = 已持有锁（含"启动前放行"）；0 = 取锁失败（当前不会发生，
 * 因为等待时间给的是 portMAX_DELAY）。必须与 Lcd_Unlock() 成对使用，
 * 全局锁顺序 lcd -> log（见 app_ui_task.c 文件头）。
 *------------------------------------------------------*/
uint8_t Lcd_Lock(void)
{
    /* 调度器没跑就没人跟 UI 抢屏幕，直接放行。
       注意：xSemaphoreTake 在调度器启动前调用是非法操作。 */
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return 1;
    return (xSemaphoreTake(m_lcd, portMAX_DELAY) == pdTRUE) ? 1 : 0;
}

/*------------------------------------------------------
 * Lcd_Unlock - 释放 LCD 绘制互斥量
 *
 * 与 Lcd_Lock() 严格配对。调度器启动前同样直接返回：那时既没取锁，
 * 对一个没被 take 过的互斥量做 give 也是非法操作。
 *------------------------------------------------------*/
void Lcd_Unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return;
    xSemaphoreGive(m_lcd);
}

/*------------------------------------------------------
 * App_UiPost - 把事件投递给 UI 任务（q_ui，深度 8）
 *
 * ev 按值拷贝进队列（app_evt_t 共 104 字节），返回后调用方可以让这个
 * 局部变量出栈。发送超时写 0：非阻塞，满了就丢并计 s_drop_ui，
 * 由诊断任务每 5s 打出来。
 *
 * 为什么不许阻塞：q_ui 的消费者 ui 是最高优先级(5)任务，它一旦卡在别处，
 * 阻塞发送只会把 touch/voice/link/door 一起拖停，而队列永远等不来空位。
 * 丢一条事件 + 一个计数器，比整个系统僵住划算。
 *
 * 调用者：touch / voice / link / door 四个任务。
 *------------------------------------------------------*/
void App_UiPost(const app_evt_t *ev)
{
    if (xQueueSend(q_ui, ev, 0) != pdTRUE)
    {
        s_drop_ui++;      /* UI 是最高优先级任务，队列满说明它自己卡在别处 */
    }
}

/*------------------------------------------------------
 * App_LinkPost - 投递一行上行文本到 link 队列（q_link）
 *
 * 把 C 字符串装进 app_link_t(LK_LINE)：逐字节拷贝并截断到
 * APP_EV_TEXT_MAX-1，末尾补 '\0'（不用 strncpy，避免长度参数写错就越界）。
 *
 * 同样是 0 超时非阻塞：q_link 满（CLOUD_PEND_MAX = 4）就丢弃并计数，
 * 同时 printf 留痕——丢的是一整行业务报文，值得看得见。
 *
 * 这里只负责"排队"，真正发出去由 link 任务在 TCP 已建立时完成；
 * 上游是 ui 任务的 Cloud_Queue()（HELLO / STATUS / DEPOSITED /
 * PICKED / CHAT: 这些行）。
 *------------------------------------------------------*/
void App_LinkPost(const char *line)
{
    app_link_t item;
    uint8_t i;

    item.kind = LK_LINE;
    for (i = 0; i < (APP_EV_TEXT_MAX - 1) && line[i]; i++)
        item.text[i] = line[i];
    item.text[i] = 0;

    if (xQueueSend(q_link, &item, 0) != pdTRUE)
    {
        s_drop_link++;
        printf("[LINK] uplink queue full, dropped: %s\r\n", line);
    }
}

/*------------------------------------------------------
 * App_FetchPost - 请求 link 任务"借链路"抓一次天气（LK_FETCH）
 *
 * 投递的只是一张便条：时钟任务并不阻塞在这里，它发完之后用
 * inflight + wait_ms(60s) 自己守超时，结果由 link 任务从 q_clock 送回。
 * 队列满就放弃本次并计 s_drop_link，下一个刷新周期会再试——
 * 天气晚几分钟不影响任何本地功能。
 *
 * 调用者：clock 任务（Clock_Task 的刷新点）。
 *------------------------------------------------------*/
void App_FetchPost(void)
{
    app_link_t item;
    item.kind  = LK_FETCH;
    item.text[0] = 0;
    if (xQueueSend(q_link, &item, 0) != pdTRUE)
    {
        s_drop_link++;
        printf("[LINK] uplink queue full, weather request dropped\r\n");
    }
}

/*------------------------------------------------------
 * App_DoorPost - 投递一个开箱请求给 door 任务（q_door）
 *
 * 三个参数压进 1 个字节，省得为 3 个字节单独定义结构体：
 *     bit0..3 = box(1..4)   bit4..5 = flow   bit6..7 = src
 *
 * 非阻塞（0 超时）：队列深度就是 BOX_COUNT(=4)，满了说明 4 个箱子的请求
 * 都还没被 door 任务消化，丢弃并计数。
 *
 * 本函数不做任何电气动作，只是"下单"；继电器由 door 任务吸合。
 * 调用者：ui 任务的 DoOpenBox()——它已先关背光并等了 50ms，投递完再
 * 自己让出 80ms 等触点和 5V 稳定，然后重初始化 LCD。
 *------------------------------------------------------*/
void App_DoorPost(uint8_t box, uint8_t flow, uint8_t src)
{
    uint8_t req = (uint8_t)((box & 0x0Fu) | (flow << 4) | (src << 6));
    if (xQueueSend(q_door, &req, 0) != pdTRUE)
    {
        s_drop_door++;
        printf("[DOOR] open request queue full, box %d dropped\r\n", (int)box);
    }
}

/*------------------------------------------------------
 * Diag_Task - 诊断任务（优先级 1，全系统最低）
 *
 * 每 5s 打印一遍运行状况，全部是只读观测，不碰任何业务状态：
 *   [DIAG] heap free / min-ever  当前堆余量与历史最低（后者才决定会不会耗尽）
 *   [DIAG] lock mask             当前吸合的继电器掩码（不在开锁流程却非 0 = bug）
 *   [DIAG] drops ui/link/door    队列满导致的丢弃计数（非 0 = 生产快于消费）
 *   [DIAG] task <名> stack left  各任务栈的历史最小剩余（单位：字）
 *
 * stack left 来自 uxTaskGetStackHighWaterMark()：看的是历史最低点，不是
 * 当前值；低于 ~128 字就该把栈加大。打印只用 printf（自动走 s_log_mtx），
 * 本任务优先级最低，慢一点也只会被更重要的任务抢占。
 *
 * 这几行是"多任务跑起来之后仍然健康"的唯一自动证据。
 *------------------------------------------------------*/
static void Diag_Task(void *arg)
{
    uint8_t i;
    (void)arg;

    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(5000));

        printf("[DIAG] heap free=%lu min-ever=%lu  lock mask=0x%X  drops ui/link/door=%lu/%lu/%lu\r\n",
               (unsigned long)xPortGetFreeHeapSize(),
               (unsigned long)xPortGetMinimumEverFreeHeapSize(),
               (unsigned)g_lock_mask,
               (unsigned long)s_drop_ui, (unsigned long)s_drop_link, (unsigned long)s_drop_door);
        for (i = 0; i < s_slot_n; i++)
        {
            printf("[DIAG] task %-6s stack left=%u words (of %u)\r\n",
                   s_slots[i].name,
                   (unsigned)uxTaskGetStackHighWaterMark(s_slots[i].handle),
                   (unsigned)s_slots[i].stack_words);
        }
    }
}

/*------------------------------------------------------
 * prvCreate - 建任务的统一入口（xTaskCreate + 登记诊断信息）
 *
 * 失败（栈或 TCB 从 heap_4 分配不到）时直接 vAssertCalled 停机：此刻
 * 内核状态已不可信，只能靠裸串口打出文件行号保住第一现场。
 *
 * 成功后把 name / handle / 申请量记进 s_slots，供 Diag_Task 打印栈高水位
 * ——这也是改栈大小后能立刻看到效果的原因（"(of N)" 直接来自这里的
 * stack 参数）。s_slots 只有 7 个槽位，满了就不再登记，只影响诊断输出。
 *
 * 参数 stack 的单位是"字"不是字节（M4 上 1 字 = 4 字节）；arg 统一给
 * NULL，任务体都自带静态状态。
 *------------------------------------------------------*/
static void prvCreate(const char *name, TaskFunction_t fn, unsigned short stack,
                      UBaseType_t prio)
{
    TaskHandle_t h = NULL;
    if (xTaskCreate(fn, name, stack, NULL, prio, &h) != pdPASS)
    {
        /* 栈或 TCB 分配失败：直接用裸串口喊，然后停机（此刻内核细节不可信） */
        vAssertCalled(__FILE__, __LINE__);
    }
    if (s_slot_n < (uint8_t)(sizeof(s_slots) / sizeof(s_slots[0])))
    {
        s_slots[s_slot_n].name        = name;
        s_slots[s_slot_n].handle      = h;
        s_slots[s_slot_n].stack_words = stack;
        s_slot_n++;
    }
}

/*------------------------------------------------------
 * App_RtosStart - 启动入口：建 IPC -> 建任务 -> 启动调度器
 *
 * main() 在外设初始化完成之后调用它，且只调用一次。分两步：
 *
 * 1) 建 IPC：4 个队列 + 1 个 LCD 互斥量。此刻系统还是单线程，这是唯一
 *    能"无竞态地创建共享对象"的时刻；任一对象建不出来（32KB heap_4 里
 *    没空间）就断言停机，别带着空句柄继续跑。队列全部按"非阻塞发送"
 *    设计，所以投递方永远不会被卡住。
 *
 * 2) 建任务并启动：顺序即优先级——ui(5) > touch/voice/door(4) >
 *    link(3) > clock(2) > diag(1) > IDLE(0)。g_sched_started 置 1 是给
 *    hooks.c 用的：断言/故障钩子据此判断能不能调 pcTaskGetName()，
 *    调度器没跑时调它是非法的。
 *
 * 正常情况下函数不返回：vTaskStartScheduler() 一去不回。万一它返回了，
 * 说明连 IDLE 任务的栈/TCB 都分配失败（堆耗尽），调度器根本没跑起来；
 * 此时函数直接返回，由 main() 打一行提示并停在 for(;;)。
 *------------------------------------------------------*/
void App_RtosStart(void)
{
    /* ---- 1) IPC：队列一律"非阻塞发送"，任何投递失败都不许卡住生产者 ---- */
    q_ui    = xQueueCreate(8, sizeof(app_evt_t));
    q_link  = xQueueCreate(CLOUD_PEND_MAX, sizeof(app_link_t));
    q_clock = xQueueCreate(2, sizeof(uint8_t));
    q_door  = xQueueCreate(BOX_COUNT, sizeof(uint8_t));
    m_lcd   = xSemaphoreCreateMutex();

    if (q_ui == NULL || q_link == NULL || q_clock == NULL ||
        q_door == NULL || m_lcd == NULL)
    {
        vAssertCalled(__FILE__, __LINE__);      /* 堆不够建对象 */
    }

    /* ---- 2) 任务。优先级：UI > 触摸/语音/门控 > 链路 > 时钟 > 诊断 > IDLE ---- */
    prvCreate("ui",    Ui_Task,    1024, 5);
    prvCreate("touch", Touch_Task,  256, 4);
    prvCreate("voice", Voice_Task,  384, 4);
    prvCreate("door",  Door_Task,   384, 4);
    prvCreate("link",  Link_Task,   768, 3);
    prvCreate("clock", Clock_Task,  320, 2);
    prvCreate("diag",  Diag_Task,   320, 1);

    g_sched_started = 1;

    printf("[RTOS] tasks up: ui/touch/voice/door/link/clock/diag, heap free=%lu\r\n\r\n",
           (unsigned long)xPortGetFreeHeapSize());

    vTaskStartScheduler();
    /* 只有堆耗尽才会走到这里 */
}
