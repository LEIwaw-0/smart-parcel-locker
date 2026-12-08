/******************************************************
**  app_flow.c - the user-facing flows driven by the state machine.
**
**  Split out of the monolithic main.c; bodies are unchanged.
******************************************************/
#include "app_flow.h"
#include "app_ctx.h"
#include "app_rtos.h"     /* App_Ms */
#include "app_door.h"
#include "app_ui.h"
#include "app_voice.h"
#include "button.h"
#include "codebox.h"
#include "keypad.h"
#include "lcd.h"
#include "ld3320.h"
#include "syn6288.h"
#include <stdio.h>
#include <string.h>

/* 1 = 这次取件由 ESP32 语音触发，ESP32 会自己播报结果，STM32 的 SYN6288 让路 */
uint8_t g_pickup_quiet = 0;

/*------------------------------------------------------
 * State_Admin - 管理员页的事件处理（目前只有"返回"）
 *
 * 命中返回按钮就退出覆盖层、整屏重绘主菜单。页面内容由
 * Menu_DrawAdmin() 画好，这里不重复画。
 *------------------------------------------------------*/
void State_Admin(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    if (Button_Scan(&s_btn_admin_back, td_held, lx, ly))
    {
        s_overlay = 0;
        s_state = ST_MENU;
        Menu_Draw();
    }
}

/*------------------------------------------------------
 * State_Menu - 主界面的事件处理（整个触摸交互的枢纽）
 *
 * 三种情况，优先级从上到下：
 *   1) 有覆盖层（对话面板 / 取件引导）：只处理面板按钮 + 返回键；
 *      引导面板下的数字键注入语音/触摸共用的 6 位缓冲
 *   2) 按住标题栏：画 3s 进度条，左半屏进投件、右半屏进管理员；
 *      起点用 App_Ms() 记时间戳，所以进度不受事件节奏影响
 *   3) 普通点击：只认"取件"大按钮
 *
 * 手指从取件按钮滑到标题栏时先清 s_pick_pressed，否则抬手会误触发取件。
 *------------------------------------------------------*/
void State_Menu(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    uint8_t i;
    static uint32_t s_title_hold = 0;
    static uint16_t s_title_w    = 0;

    /* When chat panel / pickup guide overlay is shown, only the BACK
       button is active (the menu underneath is hidden). */
    if (s_overlay)
    {
        /* pickup guide overlay: digits can be tapped as well as spoken */
        if (!s_chat_mode)
        {
            for (i = 0; i < 10; i++)
            {
                if (Button_Scan(&s_pg_btns[i], td_held, lx, ly))
                {
                    Voice_TouchDigit((uint8_t)i);
                    return;
                }
            }
            if (Button_Scan(&s_pg_btns[10], td_held, lx, ly))
            {
                Voice_HandleUndo();
                return;
            }
            if (Button_Scan(&s_pg_btns[11], td_held, lx, ly))
            {
                Voice_TouchReset();
                return;
            }
        }
        if (Button_Scan(&s_btn_back, td_held, lx, ly))
        {
            s_chat_mode = 0;
            s_chat_busy = 0;
            s_vplen = 0;
            s_vpart[0] = 0;
            Menu_Draw();
            StatusBar_Set(SRC_TOUCH, 0, "\xD2\xD1\xC8\xA1\xCF\xFB");
        }
        return;
    }

    /* ---- hidden entry: hold the title bar for 3 seconds ----
       The touch task re-announces a held finger every 50ms, so the progress
       bar advances in 50ms steps; the start of the hold is remembered as a
       timestamp so the 3s budget does not depend on the event cadence. */
    if (td_held && ly <= 35)
    {
        uint16_t w;
        uint32_t held_ms;
        /* finger slid up from the PICKUP button: drop its latched press so
           releasing on the title bar does not fire a pickup */
        if (s_pick_pressed) { s_pick_pressed = 0; PickBtn_Draw(0); }
        if (s_title_hold == 0) s_title_hold = App_Ms();
        held_ms = App_Ms() - s_title_hold;
        if (held_ms > TITLE_HOLD_MS) held_ms = TITLE_HOLD_MS;

        w = (uint16_t)((held_ms * (LCD_W - 1)) / TITLE_HOLD_MS);
        if (w != s_title_w)
        {
            s_title_w = w;
            LCD_Fill(0, 34, w, 37, COLOR_YELLOW);
            if (w < LCD_W - 1) LCD_Fill((uint16_t)(w + 1), 34, LCD_W - 1, 37, COLOR_BG);
        }
        if (held_ms >= TITLE_HOLD_MS)
        {
            s_title_hold = 0;
            s_title_w    = 0;
            LCD_Fill(0, 34, LCD_W - 1, 35, COLOR_ACCENT);
            LCD_Fill(0, 36, LCD_W - 1, 37, COLOR_BG);
            if (lx < LCD_W / 2)
            {
                s_state = ST_DEPOSIT_KEYPAD;
                Keypad_Begin("\xCD\xB6\xBC\xFE", "\xC7\xEB\xCA\xE4\xC8\xEB\xCA\xD6\xBB\xFA\xBA\xC5");
                StatusBar_Set(SRC_TOUCH, 0, "\xCD\xB6\xBC\xFE:\xC7\xEB\xCA\xE4\xC8\xEB\xCA\xD6\xBB\xFA\xBA\xC5");
            }
            else
            {
                s_state = ST_ADMIN;
                Menu_DrawAdmin();
            }
        }
        return;
    }
    if (s_title_hold)
    {
        s_title_hold = 0;
        s_title_w    = 0;
        LCD_Fill(0, 34, LCD_W - 1, 35, COLOR_ACCENT);
        LCD_Fill(0, 36, LCD_W - 1, 37, COLOR_BG);
    }

    if (PickBtn_Scan(td_held, lx, ly))
    {
        s_state = ST_PICKUP_KEYPAD;
        Keypad_Begin("\xC8\xA1\xBC\xFE", "\xC7\xEB\xCA\xE4\xC8\xEB\xC1\xF9\xCE\xBB\xCA\xFD\xD7\xD6\xC8\xA1\xBC\xFE\xC2\xEB");
        StatusBar_Set(SRC_TOUCH, 0, "\xC8\xA1\xBC\xFE:\xC7\xEB\xCA\xE4\xC8\xEB\xC8\xA1\xBC\xFE\xC2\xEB");
    }
}

/*------------------------------------------------------
 * State_DepositKeypad - 投件页：输手机号 -> 分配箱号 -> 开门
 *
 * Keypad_Scan() 三种结果：KP_CANCEL 回菜单、KP_DONE 走分配、其它只管刷新键盘。
 * DONE 时把 6 位手机号交给 CodeBox_Deposit()（写 Flash 码表并生成取件码），
 * 成功则 DoOpenBox(flow=1) + 说"门已开请投件" + 切到投件完成页；
 * 返回 0 表示 4 个箱子全满，只显示"箱已满"。
 *------------------------------------------------------*/
void State_DepositKeypad(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    char buf[8];
    KpResult r = Keypad_Scan(td_held, lx, ly, buf);
    if (r == KP_CANCEL)
    {
        s_state = ST_MENU;
        Menu_Draw();
        StatusBar_Set(SRC_TOUCH, 0, "\xC8\xA1\xBC\xFE\xC2\xEB\xD2\xD1\xC8\xA1\xBC\xFE");
    }
    else if (r == KP_DONE)
    {
        uint8_t phone[PHONE_LEN];
        uint8_t i;
        uint8_t out_code[CODE_LEN + 1];
        uint8_t box;

        for (i = 0; i < PHONE_LEN; i++) phone[i] = (uint8_t)buf[i];
        printf("[KEYPAD] Deposit phone=%.6s buf=%s\r\n", phone, buf);

        box = CodeBox_Deposit(phone, out_code);

        s_res_box = box;
        s_res_ok = (box != 0) ? 1 : 0;
        printf("[KEYPAD] Pickup result: box=%d ok=%d\r\n", box, s_res_ok);
        if (box)
        {
            char msg[24];
            memcpy(s_res_code, out_code, CODE_LEN);
            s_res_code[CODE_LEN] = 0;
            DoOpenBox(box, SRC_TOUCH, 1);
            sprintf(msg, "deposit OK #%d code=%s", box, s_res_code);
            StatusBar_Set(SRC_TOUCH, box, msg);
            SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xC3\xC5\xD2\xD1\xBF\xAA\xC7\xEB\xCD\xB6\xBC\xFE");
            printf("[DEPOSIT] phone %s -> box %d code %s\r\n", buf, box, s_res_code);
        }
        else
        {

            strcpy(s_res_msg, "\xCF\xE4\xD2\xD1\xC2\xFA");
            StatusBar_Set(SRC_TOUCH, 0, "\xCF\xE4\xD2\xD1\xC2\xFA");
            printf("[DEPOSIT] phone %s -> all boxes full\r\n", buf);
        }
        s_state = ST_DEPOSIT_DONE;
        DepositDone_Draw();
    }
}

/*------------------------------------------------------
 * Kpad_AnnounceConfirm - 6 位输满后语音复述取件码并要求确认
 *
 * 读当前缓冲 -> 置 s_kpad_confirm（防止同一次输入重复播报）-> 拼 TTS：
 * "您的取件码是 <逐位中文数字>，对吗" -> 播放 + 状态栏提示。
 * cn_digit[] 是 GBK 中文数字表，必须逐位拼，TTS 才会一位一位念。
 * tts[64] 在栈上（ui 任务栈预算）。
 *------------------------------------------------------*/
void Kpad_AnnounceConfirm(void)
{
    char code[7];
    char tts[64];
    uint8_t i;
    Keypad_GetCode(code);
    s_kpad_confirm = 1;
    strcpy(tts, "[v8][t5][m0]");
    strcat(tts, "\xC4\xFA\xB5\xC4\xC8\xA1\xBC\xFE\xC2\xEB\xCA\xC7");
    for (i = 0; i < 6; i++)
        strcat(tts, cn_digit[(uint8_t)(code[i] - 0x30)]);
    strcat(tts, ",\xB6\xD4\xC2\xF0");
    SYN_FrameInfo(0, (uint8_t *)tts);
    StatusBar_Set(SRC_VOICE, 0, "\xC7\xEB\xC8\xB7\xC8\xCF\xC8\xA1\xBC\xFE\xC2\xEB");
    printf("[KPAD] announce %s\r\n", code);
}

/*------------------------------------------------------
 * Kpad_DoPickup - 用输入的 6 位码取件（键盘路径的落地动作）
 *
 * 先 CodeBox_PickupByCode()：查到就释放该码并返回箱号，查不到返回 0。
 * 成功：填结果 -> DoOpenBox(flow=2) -> 状态栏 -> 说"门已开请取件"；
 * 失败：s_res_msg="取件码无效" + 语音提示。
 * 两条路径最后都切到取件完成页，让用户看到结果和门状态。
 *------------------------------------------------------*/
/* 取件核心：给定 6 位码，核对 → 回执 ESP32 → 开门/提示 → 切结果页。
 * src: SRC_TOUCH（键盘/触摸流程）或 SRC_VOICE（ESP32 语音流程）
 * quiet: 1 = 这次由语音触发，ESP32 会自己播报，STM32 的 SYN6288 让路 */
static void kpad_pickup_by_code(const char code[7], uint8_t src, uint8_t quiet)
{
    uint8_t codeb[CODE_LEN];
    uint8_t box, i;

    for (i = 0; i < CODE_LEN; i++) codeb[i] = (uint8_t)code[i];
    box = CodeBox_PickupByCode(codeb);
    s_res_box = box;
    s_res_ok  = (box != 0) ? 1 : 0;
    s_kpad_confirm = 0;

    /* 先回执给 ESP32，再去做 DoOpenBox / SYN6288 语音这些耗时动作——
     * 实测开门+合成语音要 1~2 秒，放在后面发会让语音端等超时。 */
    if (box)
    {
        char rep[16];
        sprintf(rep, "OK:%d", box);
        LD3320_SendLine(rep);
    }
    else
    {
        LD3320_SendLine("FAIL");
    }

    if (box)
    {
        char msg[24];
        DoOpenBox(box, src, 2);
        sprintf(msg, "pickup OK #%d", box);
        StatusBar_Set(src, box, msg);
        if (!quiet)     /* 语音模式下 ESP32 自己播报，别两边同时响 */
            SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xC3\xC5\xD2\xD1\xBF\xAA\xC7\xEB\xC8\xA1\xBC\xFE");
        printf("[KPAD] code %s -> box %d opened\r\n", code, box);
    }
    else
    {
        strcpy(s_res_msg, "\xC8\xA1\xBC\xFE\xC2\xEB\xCE\xDE\xD0\xA7");
        StatusBar_Set(src, 0, "\xC8\xA1\xBC\xFE\xC2\xEB\xCE\xDE\xD0\xA7");
        if (!quiet)
            SYN_FrameInfo(0, (uint8_t *)"[v8][t5][m0]\xCA\xB6\xB1\xF0\xCE\xDE\xD0\xA7");
        printf("[KPAD] code %s -> not found\r\n", code);
    }
    s_state = ST_PICKUP_DONE;
    PickupDone_Draw();
}

void Kpad_DoPickup(void)
{
    char code[7];
    Keypad_GetCode(code);
    kpad_pickup_by_code(code, SRC_TOUCH, g_pickup_quiet);
}

/* 语音专用入口：不碰键盘缓冲、不上屏显示那 6 位码，直接核对并进结果页。
 * （以前是把码注入键盘缓冲再走 Kpad_DoPickup，而键盘页被跳过，
 *   结果那串数字是画在当前页面上的，看起来像凭空冒出来，很突兀。） */
void Kpad_DoPickupByCode(const char *code6, uint8_t quiet)
{
    char code[7];
    uint8_t i;
    for (i = 0; i < 6; i++) code[i] = code6[i];
    code[6] = 0;
    kpad_pickup_by_code(code, SRC_VOICE, quiet);
}

/*------------------------------------------------------
 * State_PickupKeypad - 取件页：输 6 位码（触摸与语音注入同一个缓冲）
 *
 * KP_CANCEL 回菜单；KP_DONE 走 Kpad_DoPickup()；
 * 其余情况：缓冲输满就自动播报确认（s_kpad_confirm 保证只播一次），
 * 用户删位后清标志，再次输满会重新播报。
 *------------------------------------------------------*/
void State_PickupKeypad(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    char buf[8];
    KpResult r = Keypad_Scan(td_held, lx, ly, buf);
    if (r == KP_CANCEL)
    {
        s_kpad_confirm = 0;
        s_state = ST_MENU;
        Menu_Draw();
        StatusBar_Set(SRC_TOUCH, 0, "\xC8\xA1\xBC\xFE\xC2\xEB\xD2\xD1\xC8\xA1\xCF\xFB");
    }
    else if (r == KP_DONE)   /* 确认 button pressed with 6 digits */
    {
        Kpad_DoPickup();
    }
    else
    {
        /* Auto-announce once the buffer becomes full (touch or voice).
           If the user deletes digits, reset the confirm flag so the
           announcement fires again when it fills back up. */
        if (Keypad_IsFull())
        {
            if (!s_kpad_confirm)
                Kpad_AnnounceConfirm();
        }
        else
        {
            s_kpad_confirm = 0;
        }
    }
}

/*------------------------------------------------------
 * State_DoneBack - 完成页的按钮处理（投件页/取件页共用）
 *
 * 取件成功页多一个"再取一件"：回到键盘但**不打断**正在进行的开门流程——
 * 箱子会在门关闭或 30s 超时后由 door 任务收尾，Ui_DoorDone() 那时才释放码。
 * 其余情况只处理"返回"，回主菜单并整屏重绘。
 *------------------------------------------------------*/
void State_DoneBack(uint8_t td_held, uint16_t lx, uint16_t ly)
{
    /* On pickup success the screen offers "再取一件" which returns to the
       keypad without disturbing the in-progress door flow; the box is
       released automatically when the door closes or the 30s timer fires. */
    if (s_state == ST_PICKUP_DONE && s_res_ok)
    {
        if (Button_Scan(&s_btn_continue, td_held, lx, ly))
        {
            s_state = ST_PICKUP_KEYPAD;
            Keypad_Begin("\xC8\xA1\xBC\xFE", "\xC7\xEB\xCA\xE4\xC8\xEB\xC1\xF9\xCE\xBB\xCA\xFD\xD7\xD6\xC8\xA1\xBC\xFE\xC2\xEB");
            StatusBar_Set(SRC_TOUCH, 0, "\xC8\xA1\xBC\xFE:\xC7\xEB\xCA\xE4\xC8\xEB\xC8\xA1\xBC\xFE\xC2\xEB");
            return;
        }
    }
    if (Button_Scan(&s_btn_back, td_held, lx, ly))
    {

        s_state = ST_MENU;
        Menu_Draw();
    }
}
