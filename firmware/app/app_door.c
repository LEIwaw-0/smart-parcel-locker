/******************************************************
**  app_door.c - lock drive and door-open feedback tracking.
**
**  The door task is the only writer of the relay state and of the per-box
**  tracker (phase / flow / src / open time / debounce counter).  The two
**  things the screen needs are published as events: EV_DOOR_STATE while a
**  box waits for its door to close, EV_DOOR_DONE when the exchange is over
**  (and then the UI task - which owns the status bar, the TTS and the state
**  machine - finishes the flow, exactly like the old superloop did).
**
**  The PCF8574 feedback nibble is published as the read-only g_door_fb /
**  g_door_fb_ok snapshot, used by the status band and by Cloud_SendStatus.
******************************************************/
#include "app_door.h"
#include "app_ctx.h"
#include "app_rtos.h"
#include "delay.h"
#include "lcd.h"
#include "lock.h"
#include "pcf8574.h"
#include <stdio.h>

/* ---- the real tracker: written by the door task only ---- */
static uint8_t  s_phase[BOX_COUNT];
static uint8_t  s_flow[BOX_COUNT];      /* 1 = deposit, 2 = pickup, 3 = remote */
static uint8_t  s_src[BOX_COUNT];       /* status-bar source tag               */
static uint8_t  s_db[BOX_COUNT];        /* stable-reading counter              */
static uint32_t s_open_ms[BOX_COUNT];   /* App_Ms() when the box opened        */

/* ---- the UI-side shadow of the same tracker (updated from the events) ---- */
static uint8_t  s_shadow_phase[BOX_COUNT];
static uint8_t  s_shadow_flow[BOX_COUNT];

/* ---- private state: the status-band widget cache ---- */
static uint8_t  s_band_phase_cache = 0xFF;
static uint8_t  s_band_fb_cache    = 0xFF;
static uint16_t s_band_y           = 0;

/*------------------------------------------------------
 * Door_ShadowSet - 更新 UI 侧的"影子"门状态（不动真实跟踪器）
 *
 * door 任务拥有 s_phase[]（真实状态），UI 只保留一份由事件驱动的拷贝，
 * 专门用来画状态带。DoOpenBox() 会在投递请求之前先调它，这样完成页
 * 立刻就能显示"等待开门"，而不必等 door 任务把事件投回来。
 * 越界箱号直接忽略，不做任何事。
 *------------------------------------------------------*/
void Door_ShadowSet(uint8_t box, uint8_t phase, uint8_t flow)
{
    if (box < 1 || box > BOX_COUNT) return;
    s_shadow_phase[box - 1] = phase;
    s_shadow_flow[box - 1]  = flow;
}

/*------------------------------------------------------
 * Door_PostEvt - 组装一个 app_evt_t 并投给 ui 任务（非阻塞）
 *
 * door 任务对外只通过这条通道说话：EV_DOOR_STATE（阶段变化，刷新状态带）
 * 和 EV_DOOR_DONE（流程结束，由 ui 去发报文/TTS/回菜单）。
 * 队列满就丢并计 s_drop_ui——door 绝不能因为 ui 忙而停下来，否则继电器
 * 看门狗和门磁跟踪会一起停摆。
 *------------------------------------------------------*/
static void Door_PostEvt(uint8_t kind, uint8_t a, uint8_t b, uint8_t c, uint16_t x)
{
    app_evt_t ev;
    ev.kind    = kind;
    ev.a       = a;
    ev.b       = b;
    ev.c       = c;
    ev.x       = x;
    ev.y       = 0;
    ev.text[0] = 0;
    App_UiPost(&ev);
}

/*------------------------------------------------------
 * DoorPromptText - 按当前影子阶段挑状态带的提示语
 *
 * 只读 s_res_box / s_shadow_phase / s_shadow_flow，不写任何状态；
 * 通过 tx 带回文字的起始 x 坐标（中文串宽度不同，居中只能手工调）。
 * 三段文案分别对应：等待开门 / 门开中请关门 / 门已关流程完成，
 * 最后一种还要按 flow 区分"投件完成"与"取件完成"。
 *------------------------------------------------------*/
static const char *DoorPromptText(uint16_t *tx)
{
    uint8_t idx   = (uint8_t)(s_res_box - 1);
    uint8_t phase = s_shadow_phase[idx];
    uint8_t flow  = s_shadow_flow[idx];
    if (phase == DOOR_W_OPEN)
    {
        *tx = 184;
        return "\xC7\xEB\xC8\xA1\xC4\xE3\xB5\xC4\xCE\xEF\xC6\xB7";
    }
    if (phase == DOOR_W_CLOSE)
    {
        *tx = 154;
        return (flow == 1) ? "\xC3\xC5\xBF\xAA\xD6\xD0\xA3\xAC\xC7\xEB\xCD\xB6\xBC\xFE\xC7\xEB\xB9\xD8\xC3\xC5"
                           : "\xC3\xC5\xBF\xAA\xD6\xD0\xA3\xAC\xC7\xEB\xC8\xA1\xBC\xFE\xC7\xEB\xB9\xD8\xC3\xC5";
    }
    *tx = 162;
    return (flow == 1) ? "\xC3\xC5\xD2\xD1\xB9\xD8 \xCD\xB6\xBC\xFE\xCD\xEA\xB3\xC9"
                       : "\xC3\xC5\xD2\xD1\xB9\xD8 \xC8\xA1\xBC\xFE\xCD\xEA\xB3\xC9";
}

/*------------------------------------------------------
 * DoorStatus_Update - 刷新完成页上的门状态带（两行）
 *
 * 第一行是阶段提示：只在 phase 变化时重画（s_band_phase_cache 比对）；
 * 第二行是 PCF8574 的实测门磁（关/开），数据来自 g_door_fb 快照。
 * g_door_fb_ok == 0（最近一次 I2C 读失败）时只画阶段行、跳过门磁行，
 * 对应老超循环里 Lock_ReadFeedback() == 2 的分支。
 * 没有结果、箱号异常、影子还在 IDLE 时什么都不画。
 *------------------------------------------------------*/
void DoorStatus_Update(void)
{
    uint8_t fb, idx;

    if (!s_res_ok) return;
    if (s_res_box < 1 || s_res_box > BOX_COUNT) return;
    idx = (uint8_t)(s_res_box - 1);
    if (s_shadow_phase[idx] == DOOR_IDLE) return;

    /* the door task publishes the PCF8574 P4-P7 nibble into g_door_fb;
       g_door_fb_ok==0 means the last read failed, which is the old
       "Lock_ReadFeedback() == 2" case: draw the phase line, skip the FB line */
    fb = (uint8_t)((g_door_fb >> idx) & 1u);

    if (s_band_phase_cache != s_shadow_phase[idx])
    {
        const char *t;
        uint16_t tx;
        s_band_phase_cache = s_shadow_phase[idx];
        LCD_Fill(0, s_band_y, LCD_W - 1, (uint16_t)(s_band_y + 18), COLOR_BLACK);
        t = DoorPromptText(&tx);
        LCD_ShowStringCN(tx, s_band_y, t,
                         (s_shadow_phase[idx] == DOOR_DONE) ? COLOR_GREEN : COLOR_CYAN,
                         COLOR_BLACK, 2);
    }

    if (!g_door_fb_ok) return;

    if (s_band_fb_cache != fb)
    {
        const char *t = fb ? "\xD7\xB4\xCC\xAC:" : "\xD7\xB4\xCC\xAC:\xBF\xAA";
        s_band_fb_cache = fb;
        LCD_Fill(0, (uint16_t)(s_band_y + 26), LCD_W - 1, (uint16_t)(s_band_y + 46), COLOR_BLACK);
        LCD_ShowStringCN(194, (uint16_t)(s_band_y + 28), t,
                         COLOR_YELLOW, COLOR_BLACK, 2);
    }
}

/*------------------------------------------------------
 * DoorStatus_Draw - 在指定 y 处铺开门状态带并立即画一次
 *
 * 把两个缓存置 0xFF（0xFF = 强制重画）、抹掉整条带，再调
 * DoorStatus_Update()。完成页每次整屏重绘都会调它，所以它同时承担
 * "状态带复位"和"画首帧"两个职责。
 *------------------------------------------------------*/
void DoorStatus_Draw(uint16_t y)
{
    s_band_y           = y;
    s_band_phase_cache = 0xFF;
    s_band_fb_cache    = 0xFF;
    LCD_Fill(0, y, LCD_W - 1, (uint16_t)(y + 58), COLOR_BLACK);
    DoorStatus_Update();
}

/*------------------------------------------------------
 * DoOpenBox - UI 侧发起一次开箱（投递请求 + 屏蔽继电器干扰）
 *
 * 顺序有讲究：
 *   1) 先动影子，让紧随其后的完成页绘制已显示"等待开门"
 *   2) 关背光并等 50ms：卸掉大电流负载，减小吸合瞬间的电源跌落
 *   3) App_DoorPost()：真正的吸合由 door 任务做，本函数不碰继电器
 *   4) 等 80ms 让触点与 5V 稳定；这段时间 ui 会让出 CPU（door 优先级 4 <
 *      ui 的 5，vTaskDelay 期间正好让 door 任务完成吸合）
 *   5) LCD_Init()：把被继电器 EMI 打乱的 LCD 控制器重新初始化
 * flow：1 = 投件，2 = 取件，3 = 远程开箱，决定后续语音与是否释放取件码。
 *------------------------------------------------------*/
void DoOpenBox(uint8_t box_id, uint8_t src, uint8_t flow)
{
    Door_ShadowSet(box_id, DOOR_W_OPEN, flow);

    LCD_Backlight(0);
    delay_ms(50);
    App_DoorPost(box_id, flow, src);
    delay_ms(80);              /* let the relay contact + 5V rail settle */
    LCD_Init();                /* recover the LCD controller from relay EMI */
}

/******************************************************
**  per-box tracking: WAIT-OPEN -> WAIT-CLOSE -> DONE
******************************************************/
/*------------------------------------------------------
 * Door_Advance - 门状态跟踪主逻辑（200ms 一次，由 door 任务调用）
 *
 * 对每个箱子，按 Lock_ReadFeedback() 的读数推进三段状态机：
 *     WAIT_OPEN  --读到"开"连续 2 次--> WAIT_CLOSE
 *     WAIT_CLOSE --读到"关"连续 3 次--> DONE
 * 连续计数 s_db[] 就是去抖：中间任何一次反向读数都会把它清零，
 * 所以抖动不会造成误判（开箱时门还没被推开、关门时手还在门边都能扛住）。
 * 取件流程（flow == 2）另有 30s 兜底：门一直不关就按"物品已取走"收尾，
 * 避免取件码把箱子永久占住。每次状态变化都投一次事件给 ui。
 *------------------------------------------------------*/
static void Door_Advance(void)
{
    uint8_t box;

    for (box = 1; box <= BOX_COUNT; box++)
    {
        uint8_t idx   = (uint8_t)(box - 1);
        uint8_t phase = s_phase[idx];
        uint8_t fb;

        if (phase == DOOR_IDLE || phase == DOOR_DONE) continue;

        fb = Lock_ReadFeedback(box);
        if (fb == 2) continue;      /* I2C failure: skip this box */

        /* 30s safety net (pickup only): if the door never closes, treat the
           item as taken and release the box */
        if (s_flow[idx] == 2 &&
            (uint32_t)(App_Ms() - s_open_ms[idx]) >= PICKUP_TIMEOUT_MS)
        {
            s_phase[idx] = DOOR_DONE;
            s_db[idx]    = 0;
            Door_PostEvt(EV_DOOR_DONE, box, s_flow[idx], s_src[idx], 1);
            continue;
        }

        if (phase == DOOR_W_OPEN)
        {
            if (fb == 1)
            {
                if (++s_db[idx] >= 2)
                {
                    s_db[idx]    = 0;
                    s_phase[idx] = DOOR_W_CLOSE;
                    Door_PostEvt(EV_DOOR_STATE, box, DOOR_W_CLOSE, s_flow[idx], 0);
                }
            }
            else s_db[idx] = 0;
        }
        else /* DOOR_W_CLOSE */
        {
            if (fb == 0)
            {
                if (++s_db[idx] >= 3)
                {
                    s_db[idx]    = 0;
                    s_phase[idx] = DOOR_DONE;
                    Door_PostEvt(EV_DOOR_DONE, box, s_flow[idx], s_src[idx], 0);
                }
            }
            else s_db[idx] = 0;
        }
    }
}

/*------------------------------------------------------
 * Door_Task - 门控任务（优先级 4，20ms 节拍 + q_door 请求驱动）
 *
 * 一轮四件事：
 *   1) Lock_Tick()：继电器自动断电看门狗（电磁锁绝不允许超时通电），
 *      并把当前吸合掩码发布到 g_lock_mask 给诊断/云端看
 *   1b) 只要有一路继电器在吸合，每 200ms 打一行"期望掩码 vs 硬件回读"，
 *      粘连/驱动坏了立刻能在串口上看见 MISMATCH
 *   2) 每 200ms 读 PCF8574 的 P4-P7 门磁，发布 g_door_fb / g_door_fb_ok，
 *      再调 Door_Advance() 推进跟踪
 *   3) 阻塞等 q_door（最多 DOOR_LOCK_MS，顺带当 20ms 节拍）：收到请求就
 *      记录 flow/src、吸合继电器、投 EV_DOOR_STATE
 *
 * 它是继电器和跟踪表的唯一写者；ui 只能通过 q_door 与影子副本访问。
 *------------------------------------------------------*/
void Door_Task(void *arg)
{
    uint32_t next_fb_ms = 0;
    uint32_t hb_ms      = 0;
    uint8_t  prev_fbnib = 0xFF;
    uint8_t  fb_first   = 1;
    uint8_t  req;

    (void)arg;

    for (;;)
    {
        uint32_t now = App_Ms();

        /* 1) relay auto-off: the 2s solenoid protection */
        Lock_Tick();
        g_lock_mask = Lock_GetActiveMask();

        /* 1b) heartbeat: while any relay is on, log the mask every 200ms */
        if (Lock_IsOpen(1) || Lock_IsOpen(2) || Lock_IsOpen(3) || Lock_IsOpen(4))
        {
            if ((uint32_t)(now - hb_ms) >= 200u)
            {
                uint8_t exp_mask = Lock_GetActiveMask();
                uint8_t rb_mask  = Lock_HW_ReadBack();
                hb_ms = now;
                if (rb_mask == 0xFF)
                    printf("HB: %lums exp=0x%X readback fail\r\n", (unsigned long)now, exp_mask);
                else
                    printf("HB: %lums exp=0x%X real=0x%X %s\r\n", (unsigned long)now, exp_mask, rb_mask,
                           (rb_mask == exp_mask) ? "ok" : "MISMATCH");
            }
        }
        else
        {
            hb_ms = now;
        }

        /* 2) PCF8574 P4-P7 poll + door tracking, 200ms */
        if ((int32_t)(now - next_fb_ms) >= 0)
        {
            uint8_t fraw;
            next_fb_ms = now + DOOR_FB_POLL_MS;
            if (PCF8574_ReadByte(&fraw) == 0)
            {
                uint8_t nib = (uint8_t)((fraw >> 4) & 0x0F);
                g_door_fb    = nib;          /* bit(i-1) = box i open */
                g_door_fb_ok = 1;
                if (fb_first || nib != prev_fbnib)
                {
                    printf("FB P7..P4=%d%d%d%d\r\n",
                           (nib >> 3) & 1, (nib >> 2) & 1, (nib >> 1) & 1, nib & 1);
                    prev_fbnib = nib;
                    fb_first   = 0;
                }
            }
            else
            {
                g_door_fb_ok = 0;
            }
            Door_Advance();
        }

        /* 3) one open request, or just the 20ms watchdog tick */
        if (xQueueReceive(q_door, &req, pdMS_TO_TICKS(DOOR_LOCK_MS)) == pdTRUE)
        {
            uint8_t box  = (uint8_t)(req & 0x0Fu);
            uint8_t flow = (uint8_t)((req >> 4) & 0x03u);
            uint8_t src  = (uint8_t)((req >> 6) & 0x03u);

            if (box >= 1 && box <= BOX_COUNT)
            {
                uint8_t idx = (uint8_t)(box - 1);
                s_flow[idx]    = flow;
                s_src[idx]     = src;
                s_phase[idx]   = DOOR_W_OPEN;
                s_open_ms[idx] = App_Ms();
                s_db[idx]      = 0;
                Lock_Open(box);
                g_lock_mask = Lock_GetActiveMask();
                printf("[DOOR] box %d open (flow %d src %d)\r\n",
                       (int)box, (int)flow, (int)src);
                Door_PostEvt(EV_DOOR_STATE, box, DOOR_W_OPEN, flow, 0);
            }
        }
    }
}
