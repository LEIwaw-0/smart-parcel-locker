/******************************************************
**  app_ui_task.c - the UI task: event dispatch + deadlines.
**
**  This is the old superloop, turned inside out.  Instead of polling the
**  touch panel, the voice board, the cloud and the door feedback every 5ms,
**  the task blocks on q_ui and reacts to what actually happened:
**
**      EV_TOUCH       -> run the current screen's State_*(td_held, lx, ly)
**      EV_VOICE       -> keypad injection / pickup code / wake / CMD
**      EV_CLOUD_LINE  -> Cloud_HandleLine()
**      EV_DOOR_STATE  -> move the door shadow, repaint the status band
**      EV_DOOR_DONE   -> finish the deposit / pickup flow (code table,
**                        TTS, status bar, back to the menu)
**
**  The queue receive has a timeout, but it is NOT a poll: it only exists so
**  the three deadlines below still get serviced -
**
**      chat idle 25s       -> leave chat mode
**      voice hint 2s/5s    -> put the menu hint line back to standby
**      cloud STATUS 2s     -> one uplink line, if the link is idle
**      door band 200ms     -> repaint the band while a DONE screen is up
**
**  The UI task is the only writer of the LCD apart from the clock task, so
**  every path that draws runs under m_lcd (lock order: lcd -> log).
******************************************************/
#include "app_rtos.h"
#include "app_ctx.h"
#include "app_ui.h"
#include "app_flow.h"
#include "app_voice.h"
#include "app_cloud.h"
#include "app_door.h"
#include "codebox.h"
#include "keypad.h"
#include "ld3320.h"
#include "lcd.h"
#include "syn6288.h"
#include <stdio.h>
#include <string.h>

/* ---- private state: the menu hint's lifetime (was s_vox_flash) ---- */
static uint8_t  s_vox_active = 0;
static uint32_t s_vox_until  = 0;

/*------------------------------------------------------
 * Ui_HintStart - 让底部提示行在 ms 毫秒后自动恢复待机文案
 *
 * 只记一个截止时间 s_vox_until；真正的恢复动作在 Ui_Task 的循环里做，
 * 所以这里不画、不阻塞。
 *------------------------------------------------------*/
static void Ui_HintStart(uint32_t ms)
{
    s_vox_active = 1;
    s_vox_until  = App_Ms() + ms;
}

/*------------------------------------------------------
 * Ui_HintCancel - 取消提示行的自动恢复
 *
 * 用在"等用户回答对/错"这类场景：这时提示行必须留在原地，不能被定时器
 * 悄悄改回待机文案。
 *------------------------------------------------------*/
static void Ui_HintCancel(void)
{
    s_vox_active = 0;
}

/*------------------------------------------------------
 * Ui_Touch - 把一次触摸采样分发给当前屏幕的状态机
 *
 * 按 s_state 转发到 State_Menu / State_DepositKeypad / State_DoneBack /
 * State_PickupKeypad / State_Admin。所有按钮的按下/抬起判定都在那些
 * State_* 里完成，这里只做路由——这正是"事件驱动"替代"每 5ms 轮询"的
 * 关键一层。
 *------------------------------------------------------*/
static void Ui_Touch(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    switch (s_state)
    {
    case ST_MENU:           State_Menu(td_held, lx, ly); break;
    case ST_DEPOSIT_KEYPAD: State_DepositKeypad(td_held, lx, ly); break;
    case ST_DEPOSIT_DONE:   State_DoneBack(td_held, lx, ly); break;
    case ST_PICKUP_KEYPAD:  State_PickupKeypad(td_held, lx, ly); break;
    case ST_PICKUP_DONE:    State_DoneBack(td_held, lx, ly); break;
    case ST_ADMIN:          State_Admin(td_held, lx, ly); break;
    }
}

/*------------------------------------------------------
 * Ui_Voice - 分发一条语音事件
 *
 * 两条完全不同的处理路径：
 *   取件键盘态（ST_PICKUP_KEYPAD）：语音与触摸共用同一个数字缓冲，
 *     所以数字/删除/整码/重输都直接注入 Keypad_*，不经过 Voice_Handle*
 *   其它屏幕：走 Voice_HandleDigit/Undo/Pending/Retry/Code/Wake 那套业务
 *     （6 位码要先复述、等用户说"对/错"，期间用 s_voice_pending 挡住新数字）
 * VS_RAW 只更新底部提示行（串口已回显过原始数据，界面不再重复）。
 *------------------------------------------------------*/
static void Ui_Voice(const app_evt_t *ev)
{
    switch (ev->a)
    {
    case VS_RAW:
        /* the same idiom as Voice_HandleCode(): the pickup-guide overlay
           keeps its partial-code panel, everywhere else (including the chat
           panel) the new line replaces the menu hint */
        if (s_state == ST_MENU && (!s_overlay || s_chat_mode))
        {
            Menu_DrawVoxHint(ev->text);
            Ui_HintStart(ev->b ? VOX_HINT_LONG_MS : VOX_HINT_MS);
        }
        break;

    case VS_CHAT_WAKE:
        Voice_HandleChatWake();
        break;

    case VS_CHAT:
        if (s_chat_mode) Chat_HandleKeyword(ev->b);
        break;

    case VS_DIGIT:
    case VS_UNDO:
    case VS_PENDING:
    case VS_RETRY:
    case VS_CODE:
    case VS_CMD:
        /* ESP32 语音模块的「确认开柜」：CODE:DDDDDD 到达时，如果当时不在取件键盘页
         * （比如停在主菜单），旧代码会直接把它丢掉 —— 表现为用户说「确认」之后
         * 门不开、ESP32 也等不到 OK/FAIL。这里改成：先自动切到取件页、注入 6 位码，
         * 再走同一个 Kpad_DoPickup()（核对取件码 → 有效才开门 → 回 OK/FAIL）。 */
        if (ev->a == VS_CODE && s_state != ST_PICKUP_KEYPAD)
        {
            /* 语音取件：不在屏幕上画键盘、也不把 6 位码显示出来（那样很突兀），
             * 只给一行"正在核对取件码"，核对完直接跳结果页。
             * 回执仍然在核对之后、开门之前发给 ESP32，延迟不受影响。 */
            StatusBar_Set(SRC_VOICE, 0, "\xD5\xFD\xD4\xDA\xBA\xCB\xB6\xD4\xC8\xA1\xBC\xFE\xC2\xEB");
            printf("[VOICE][KPAD] voice pickup %s\r\n", ev->text);
            g_pickup_quiet = 1;      /* 让 ESP32 独占播报 */
            Kpad_DoPickupByCode(ev->text, 1);
            g_pickup_quiet = 0;
            break;
        }
        if (s_state == ST_PICKUP_KEYPAD)
        {
            switch (ev->a)
            {
            case VS_DIGIT:
                Keypad_InjectDigit((char)(0x30 + ev->c));
                printf("[VOICE][KPAD] digit val=%d\r\n", (int)ev->c);
                break;
            case VS_UNDO:
            {
                char tmp[7];
                uint8_t n = Keypad_GetCode(tmp);
                uint8_t k;
                Keypad_ClearAll();
                for (k = 0; k + 1 < n; k++)
                    Keypad_InjectDigit(tmp[k]);
                s_kpad_confirm = 0;
                printf("[VOICE][KPAD] undo\r\n");
                break;
            }
            case VS_PENDING:
            {
                uint8_t k;
                Keypad_ClearAll();
                for (k = 0; k < 6; k++)
                    Keypad_InjectDigit(ev->text[k]);
                printf("[VOICE][KPAD] pending %s\r\n", ev->text);
                Kpad_AnnounceConfirm();
                break;
            }
            case VS_RETRY:
                Keypad_ClearAll();
                s_kpad_confirm = 0;
                SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xC7\xEB\xD6\xD8\xCB\xB5");
                StatusBar_Set(SRC_VOICE, 0, "\xC7\xEB\xD6\xD8\xD0\xC2\xCA\xE4\xC8\xEB");
                printf("[VOICE][KPAD] retry\r\n");
                break;
            case VS_CODE:
                printf("[VOICE][KPAD] confirm %s\r\n", ev->text);
                g_pickup_quiet = 1;  /* 让 ESP32 独占播报 */
                Kpad_DoPickup();
                g_pickup_quiet = 0;
                break;
            default: /* VS_CMD */
                if (ev->b == LD_CMD_PASSWORD)
                {
                    SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xD4\xDA\xB5\xC4\xC7\xEB\xCB\xB5");
                    StatusBar_Set(SRC_VOICE, 0, "\xC7\xEB\xCB\xB5\xC8\xA1\xBC\xFE\xC2\xEB");
                    printf("[VOICE][KPAD] wake\r\n");
                }
                else if (ev->b == LD_CMD_NO_PASSWD)
                {
                    /* keep the keypad screen & the entered digits: just ask
                       the user to wake the recognition again */
                    printf("[VOICE][KPAD] timeout (keep screen)\r\n");
                    StatusBar_Set(SRC_VOICE, 0, "\xC7\xEB\xCB\xB5\xD0\xA1\xD3\xA3\xBC\xCC\xD0\xF8");
                }
                else
                {
                    printf("[CMD] %d\r\n", (int)ev->b);
                }
                break;
            }
        }
        else
        {
            char code[7];
            memcpy(code, ev->text, 7);   /* text is APP_EV_TEXT_MAX bytes */
            code[6] = 0;
            switch (ev->a)
            {
            case VS_DIGIT:
                Voice_HandleDigit(ev->b, ev->c);
                break;
            case VS_UNDO:
                Voice_HandleUndo();
                break;
            case VS_PENDING:
                s_voice_pending = 1;
                Ui_HintCancel();
                printf("[VOICE] pending %s\r\n", code);
                Voice_HandlePending(code);
                break;
            case VS_RETRY:
                s_voice_pending = 0;
                Voice_HandleRetry();
                break;
            case VS_CODE:
                s_voice_pending = 0;
                printf("[VOICE] code %s\r\n", code);
                Voice_HandleCode(code);
                break;
            default: /* VS_CMD */
                if (ev->b == LD_CMD_PASSWORD)
                {
                    if (s_chat_mode)
                    {
                        s_chat_mode = 0;
                        s_chat_busy = 0;
                        printf("[CHAT] exit wake\r\n");
                    }
                    Voice_HandleWake();
                }
                else if (ev->b == LD_CMD_NO_PASSWD)
                {
                    if (s_chat_mode)
                    {
                        s_chat_mode = 0;
                        s_chat_busy = 0;
                        printf("[CHAT] exit timeout\r\n");
                    }
                    printf("[VOICE] timeout\r\n");
                    s_voice_pending = 0;
                    s_vplen    = 0;
                    s_vpart[0] = 0;
                    StatusBar_Set(SRC_VOICE, 0, "\xD3\xEF\xD2\xF4\xB3\xAC\xCA\xB1\xC7\xEB\xD6\xD8\xCB\xB5");
                    if (s_state == ST_MENU)
                        Menu_DrawVoxHint("\xB3\xAC\xCA\xB1 \xD6\xD8\xCB\xB5\xD0\xA1\xD3\xA3");
                }
                else
                {
                    printf("[CMD] %d\r\n", (int)ev->b);
                }
                break;
            }
        }
        break;

    default:
        break;
    }
}

/*------------------------------------------------------
 * Ui_DoorState - 处理门阶段变化：同步影子，必要时刷新状态带
 *
 * 只有当前画面是投件/取件完成页时才重画，其它页面（菜单、键盘页）
 * 用户根本看不到状态带，重画纯属浪费 SPI 带宽。
 *------------------------------------------------------*/
static void Ui_DoorState(const app_evt_t *ev)
{
    Door_ShadowSet(ev->a, ev->b, ev->c);
    if (s_state == ST_DEPOSIT_DONE || s_state == ST_PICKUP_DONE)
        DoorStatus_Update();
}

/*------------------------------------------------------
 * Ui_DoorDone - 一次取放流程结束时的收尾（只在 ui 任务里跑）
 *
 * 顺序刻意与老超循环保持一致：先释放/保留取件码 -> 给服务器发一行 ->
 * 语音播报 -> 更新状态栏 -> 最后才把完成页收掉。
 * 四种情形：
 *   ev->x = 1（30s 超时）   门一直没关，按"已取走"处理：清码 + PICKED
 *   flow = 1（投件）        发 DEPOSITED，码保留给用户
 *   flow = 2（取件）        清码 + 发 PICKED
 *   flow = 3（远程开箱）    不动码，只提示门已关
 * 只有当完成页显示的还是这个箱子时才回主菜单，避免把用户后来切到的
 * 页面强行覆盖掉。
 *------------------------------------------------------*/
static void Ui_DoorDone(const app_evt_t *ev)
{
    uint8_t box  = ev->a;
    uint8_t flow = ev->b;
    uint8_t src  = ev->c;
    char    line[CLOUD_PEND_LEN];

    Door_ShadowSet(box, DOOR_DONE, flow);

    if (ev->x)
    {
        /* 30s timeout: the box was left ajar, the item is taken */
        CodeBox_Clear(box);
        sprintf(line, "PICKED %d", (int)box);
        Cloud_Queue(line);
        SYN_FrameInfo(0, (uint8_t *)((flow == 1) ? "[v8][t5][m0]\xCD\xB6\xBC\xFE\xCD\xEA\xB3\xC9"
                                                : "[v8][t5][m0]\xC8\xA1\xBC\xFE\xCD\xEA\xB3\xC9"));
        StatusBar_Set(src, box, (flow == 1) ? "\xCD\xB6\xBC\xFE\xCD\xEA\xB3\xC9"
                                            : "\xB3\xAC\xCA\xB1\xD2\xD1\xCD\xEA\xB3\xC9");
        printf("[DOOR] box %d timeout, flow %d complete\r\n", (int)box, (int)flow);
    }
    else if (flow == 1)
    {
        sprintf(line, "DEPOSITED %d", (int)box);
        Cloud_Queue(line);
        SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xCD\xB6\xBC\xFE\xCD\xEA\xB3\xC9");
        StatusBar_Set(src, box, "\xCD\xB6\xBC\xFE\xCD\xEA\xB3\xC9");
        printf("[DOOR] box %d closed, flow %d complete\r\n", (int)box, (int)flow);
    }
    else if (flow == 2)
    {
        CodeBox_Clear(box);
        sprintf(line, "PICKED %d", (int)box);
        Cloud_Queue(line);
        SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xC8\xA1\xBC\xFE\xCD\xEA\xB3\xC9");
        StatusBar_Set(src, box, "\xC8\xA1\xBC\xFE\xCD\xEA\xB3\xC9");
        printf("[DOOR] box %d closed, flow %d complete\r\n", (int)box, (int)flow);
    }
    else
    {
        /* remote open: no code to release, just confirm the door closed */
        SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xC3\xC5\xD2\xD1\xB9\xD8");
        StatusBar_Set(src, box, "\xD2\xD1\xB9\xD8\xC3\xC5");
        printf("[DOOR] box %d closed, flow %d complete\r\n", (int)box, (int)flow);
    }

    if (s_res_box == box &&
        (s_state == ST_PICKUP_DONE || s_state == ST_DEPOSIT_DONE))
    {
        s_state = ST_MENU;
        Menu_Draw();
    }
}

/*------------------------------------------------------
 * Ui_Task - UI 任务主循环（优先级 5，全系统最高）
 *
 * 每轮：阻塞等 q_ui（最多 UI_TICK_MS=50ms）-> 取锁 -> 按事件类型分发
 * -> 处理四个截止时间 -> 发布快照 -> 解锁。
 *
 * 四个截止时间都是"没有事件也必须做"的事：
 *   聊天 25s 无输入退出 / 语音提示行 2s~5s 后恢复待机 /
 *   每 2s 一行 STATUS 上行 / 完成页每 200ms 刷一次门状态带
 *
 * 为什么整轮都持 m_lcd：几乎所有分支都会画图，逐段取放锁反而容易漏；
 * 持锁期间只做内存操作与 SPI 绘制，不做阻塞等待，所以 clock 任务不会被饿死。
 * 队列接收用超时而不是纯阻塞，正是为了这几个截止时间。
 *------------------------------------------------------*/
void Ui_Task(void *arg)
{
    uint32_t next_status = 0;
    uint32_t next_band   = 0;
    app_evt_t ev;

    (void)arg;

    for (;;)
    {
        uint8_t   got = (xQueueReceive(q_ui, &ev, pdMS_TO_TICKS(UI_TICK_MS)) == pdTRUE);
        uint32_t  now;

        /* the whole UI path draws, and the clock task draws the clock card
           from the other side; lock order everywhere is lcd -> log */
        Lcd_Lock();

        if (got)
        {
            switch (ev.kind)
            {
            case EV_TOUCH:       Ui_Touch(ev.a, ev.x, ev.y); break;
            case EV_VOICE:       Ui_Voice(&ev); break;
            case EV_CLOUD_LINE:  Cloud_HandleLine(ev.text); break;
            case EV_DOOR_STATE:  Ui_DoorState(&ev); break;
            case EV_DOOR_DONE:   Ui_DoorDone(&ev); break;
            default: break;
            }
        }

        now = App_Ms();

        /* 1) chat lease: 25s of silence ends it */
        if (s_chat_mode && (uint32_t)(now - s_chat_tick) > CHAT_IDLE_MS)
        {
            s_chat_mode  = 0;
            s_chat_busy  = 0;
            StatusBar_Set(SRC_VOICE, 0, "\xB6\xD4\xBB\xB0\xD2\xD1\xB3\xAC\xCA\xB1");
            if (s_state == ST_MENU) Menu_DrawVoxHint(0);
            printf("[CHAT] idle timeout\r\n");
        }

        /* 2) the voice hint line goes back to standby */
        if (s_vox_active && (int32_t)(now - s_vox_until) >= 0)
        {
            s_vox_active = 0;
            if (s_state == ST_MENU && !s_overlay && !s_voice_pending)
                Menu_DrawVoxHint(0);
        }

        /* 3) one STATUS uplink every 2s, if the link is idle */
        if ((int32_t)(now - next_status) >= 0)
        {
            next_status = now + CLOUD_STATUS_MS;
            Cloud_StatusTick();
        }

        /* 4) the door band on the DONE screens (it also follows the door
              contacts, which are not events) */
        if ((int32_t)(now - next_band) >= 0)
        {
            next_band = now + DOOR_FB_POLL_MS;
            if (s_state == ST_DEPOSIT_DONE || s_state == ST_PICKUP_DONE)
                DoorStatus_Update();
        }

        /* 5) publish the lamps the other tasks read */
        g_ui_screen = (uint8_t)((s_state == ST_MENU && !s_overlay) ? 1 : 0);
        g_chat_busy = s_chat_busy;

        Lcd_Unlock();
    }
}
