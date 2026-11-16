/******************************************************
**  app_ui.c - title bar, cards, menu, overlays, DONE screens
**             and the status bar.
**
**  Split out of the monolithic main.c; bodies are unchanged.
******************************************************/
#include "app_ui.h"
#include "app_ctx.h"
#include "app_rtos.h"     /* App_Ms / g_voice_seen / g_link_status snapshots */
#include "app_clock.h"
#include "app_door.h"     /* DoorStatus_Draw on the DONE screens */
#include "codebox.h"
#include "lcd.h"
#include <stdio.h>
#include <string.h>

/* ---- private state (single-module owners stayed static) ---- */
static char    s_last_msg[40] = "\xCF\xB5\xCD\xB3\xBE\xCD\xD0\xF7";
static uint8_t s_link_shown = 0xFF;   /* 0xFF = repaint needed */

/*------------------------------------------------------
 * StatusBar_Draw - 重画底部状态栏（底色 + 高亮线 + s_last_msg）
 *
 * 只重画屏幕最下面这一条带，不动其它区域——SPI 屏上全屏重绘会明显闪烁。
 * 调用者必须已持有 m_lcd。
 *------------------------------------------------------*/
static void StatusBar_Draw(void)
{
    LCD_Fill(0, STATUS_BAR_Y, LCD_W - 1, LCD_H - 1, COLOR_PANEL);
    LCD_Fill(0, STATUS_BAR_Y, LCD_W - 1, STATUS_BAR_Y + 1, COLOR_ACCENT);
    LCD_ShowStringCN(8, STATUS_BAR_Y + 5, s_last_msg, COLOR_TEXT, COLOR_PANEL, 1);
}

/*------------------------------------------------------
 * StatusBar_Set - 更新状态栏文字并立刻重画
 *
 * src 决定前缀标签（"语音"/"触屏"），box_id 非 0 时拼成 "[触屏] #2 xxx"。
 * 文本先格式化进局部 buf[48]，再拷进静态 s_last_msg：菜单整屏重绘时
 * StatusBar_Draw() 只认 s_last_msg，所以这行提示能"活过"重绘。
 *------------------------------------------------------*/
void StatusBar_Set(uint8_t src, uint8_t box_id, const char *msg)
{
    char buf[48];
    const char *tag = (src == SRC_VOICE) ? "\xD3\xEF\xD2\xF4" : "\xB4\xA5\xC3\xFE";
    if (box_id)
        snprintf(buf, sizeof(buf), "[%s] #%d %s", tag, box_id, msg);
    else
        snprintf(buf, sizeof(buf), "[%s] %s", tag, msg);
    strncpy(s_last_msg, buf, sizeof(s_last_msg) - 1);
    s_last_msg[sizeof(s_last_msg) - 1] = 0;
    StatusBar_Draw();
}

/*------------------------------------------------------
 * TitleBar_Draw - 画标题栏（渐变底 + 高亮分隔线 + 标题文字）
 *
 * 顺手把 s_link_shown 置 0xFF，强制下一次 TitleBar_DrawLink() 重画徽标；
 * 少了这行，菜单重绘后徽标会停留在旧状态。
 * 标题栏同时是"隐藏入口"：按住它 3s 进管理员/投件页（见 State_Menu）。
 *------------------------------------------------------*/
static void TitleBar_Draw(void)
{
    LCD_FillGradV(0, 0, LCD_W - 1, 33, UI_TITLE_TOP, UI_TITLE_BOT);
    LCD_Fill(0, 34, LCD_W - 1, 35, COLOR_ACCENT);
    LCD_ShowStringCN(14, 1, "\xD6\xC7\xC4\xDC\xBF\xEC\xB5\xDD\xB9\xF1", COLOR_WHITE, UI_TITLE_MID, 2);
    s_link_shown = 0xFF;
}

/*------------------------------------------------------
 * TitleBar_DrawLink - 右上角链路徽标（已连接 / 未连接）
 *
 * 只看两个只读快照：g_link_up（TCP 已建立）或 g_link_fetch（正在借链路抓
 * 天气），任一为真就显示"已连接"。
 * 用 s_link_shown 缓存上次状态，没变化就直接返回——这个函数每轮 ui 循环
 * 都会被调用，不缓存就会变成无意义的 SPI 刷屏。
 *------------------------------------------------------*/
void TitleBar_DrawLink(void)
{
    /* the link task publishes both lamps; the badge semantics are unchanged:
       "connected" while the relay TCP is up, or while a weather fetch owns
       the link". */
    uint8_t up = (uint8_t)((g_link_up || g_link_fetch) ? 1 : 0);
    if (s_link_shown == up) return;
    s_link_shown = up;
    LCD_FillRound(340, 4, 470, 30, 13, COLOR_BG);
    LCD_ShowStringCN(381, 9, up ? "\xD2\xD1\xC1\xAC\xBD\xD3" : "\xCE\xB4\xC1\xAC\xBD\xD3",
                     up ? COLOR_GREEN : COLOR_GRAY, COLOR_BG, 1);
}

/*------------------------------------------------------
 * PickBtn_Draw - 画主界面右侧的"取件"大按钮
 *
 * pressed 只影响配色（按下更深、边框更亮），不改布局；
 * 两行文案：大字"取件" + 小字"请输入六位取件码"。
 *------------------------------------------------------*/
void PickBtn_Draw(uint8_t pressed)
{
    uint16_t bg = pressed ? 0x1C29 : 0x2E6E;
    LCD_FillRound(PICK_X1, PICK_Y1, PICK_X2, PICK_Y2, 18, bg);
    LCD_DrawRoundRect(PICK_X1, PICK_Y1, PICK_X2, PICK_Y2, 18,
                      pressed ? COLOR_WHITE : 0x5EB1);
    LCD_ShowStringCN(208, 210, "\xC8\xA1\xBC\xFE", COLOR_WHITE, bg, 2);
    LCD_ShowStringCN(176, 248, "\xC7\xEB\xCA\xE4\xC8\xEB\xC1\xF9\xCE\xBB\xC8\xA1\xBC\xFE\xC2\xEB", 0xCFDB, bg, 1);
}

/*------------------------------------------------------
 * PickBtn_Scan - "取件"大按钮的按下/抬起检测（返回 1 = 一次点击）
 *
 * 语义与 Button_Scan() 相同，但命中范围用的是 PICK_X1..PICK_Y2 这组宏：
 * 这个按钮是手画的圆角块，没有 Button_t 结构体。
 * 按下态记在全局 s_pick_pressed 里，因为手指从按钮滑到标题栏时
 * State_Menu 要能把它清掉，否则抬手会误触发取件。
 *------------------------------------------------------*/
uint8_t PickBtn_Scan(uint8_t touch_down, uint16_t x, uint16_t y)
{
    uint8_t click = 0;
    if (touch_down && x >= PICK_X1 && x <= PICK_X2 &&
                      y >= PICK_Y1 && y <= PICK_Y2)
    {
        if (!s_pick_pressed) { s_pick_pressed = 1; PickBtn_Draw(1); }
    }
    else
    {
        if (s_pick_pressed)
        {
            if (!touch_down) click = 1;   /* lifted on the button = click */
            s_pick_pressed = 0;
            PickBtn_Draw(0);
        }
    }
    return click;
}

/*------------------------------------------------------
 * Menu_DrawVoxHint - 主界面底部的语音提示行
 *
 * 三种显示：
 *   有识别文本        -> "听到:xxx"（黄字）
 *   从没有过 LD3320 数据且开机已超 5s -> 红字"语音模块无响应 请检查接线"
 *   其余              -> 待机提示"取件说小樱 对话说小智"
 * 只刷 274..293 这一条，属于"高频小面积重绘"。
 *------------------------------------------------------*/
void Menu_DrawVoxHint(const char *raw)
{
    char buf[48];
    LCD_Fill(0, 274, LCD_W - 1, 293, COLOR_BG);
    if (raw && raw[0])
    {
        strcpy(buf, "\xCC\xFD\xB5\xBD:");
        strncat(buf, raw, sizeof(buf) - strlen(buf) - 1);
        LCD_ShowStringCN(8, 277, buf, COLOR_YELLOW, COLOR_BG, 1);
    }
    else if (!g_voice_seen && App_Ms() > 5000)   /* 5s with no LD3320 data */
    {
        LCD_ShowStringCN(140, 277, "\xD3\xEF\xD2\xF4\xC4\xA3\xBF\xE9\xCE\xDE\xCF\xEC\xD3\xA6 \xC7\xEB\xBC\xEC\xB2\xE9\xBD\xD3\xCF\xDF", COLOR_RED, COLOR_BG, 1);
    }
    else
    {
        LCD_ShowStringCN(156, 277, "\xC8\xA1\xBC\xFE\xCB\xB5\xD0\xA1\xD3\xA3 \xB6\xD4\xBB\xB0\xCB\xB5\xD0\xA1\xD6\xC7", COLOR_DIM, COLOR_BG, 1);
    }
}

/*------------------------------------------------------
 * Menu_DrawChatPanel - 画"小智对话"覆盖层（进入对话模式时）
 *
 * 置 s_overlay = 1，让 State_Menu 之后只响应返回键；铺 10 个关键词按钮
 * （纯展示，真正的输入来自 LD3320 的关键词识别），底部画返回按钮并更新
 * 状态栏。关键词表是 static const，不占栈。
 *------------------------------------------------------*/
void Menu_DrawChatPanel(void)
{
    s_overlay = 1;
    static const char *kw[12] = {
        "\xC4\xE3\xBA\xC3","\xBD\xB2\xB8\xF6\xD0\xA6\xBB\xB0","\xD4\xD9\xBC\xFB","\xD0\xBB\xD0\xBB",
        "\xBF\xAA\xC6\xF4","\xB9\xD8\xB1\xD5","\xC4\xE3\xCA\xC7\xCB\xAD","\xBD\xF1\xCC\xEC\xCC\xEC\xC6\xF8",
        "\xCF\xD6\xD4\xDA\xBC\xB8\xB5\xE3","\xC8\xA1\xBC\xFE","",""
    };
    uint8_t i;
    LCD_Clear(0x18C3);
    LCD_ShowStringCN(170, 8, "\xC7\xEB\xCB\xB5\xB9\xD8\xBC\xFC\xB4\xCA", COLOR_YELLOW, 0x18C3, 2);
    for (i = 0; i < 10; i++)
    {
        uint16_t col = i % 4;
        uint16_t row = i / 4;
        uint16_t x = 20 + col * 115;
        uint16_t y = 50 + row * 55;
        LCD_Fill(x, y, x + 105, y + 45, 0x2E59);
        LCD_ShowStringCN(x + 8, y + 12, kw[i], COLOR_WHITE, 0x2E59, 2);
    }
    LCD_ShowStringCN(120, 210, "\xCB\xB5\xD0\xA1\xD6\xC7\xBB\xBD\xD0\xD1 \xD4\xD9\xCB\xB5\xB9\xD8\xBC\xFC\xB4\xCA", COLOR_YELLOW, 0x18C3, 2);

    s_btn_back.x = 180; s_btn_back.y = 235;
    s_btn_back.w = 120; s_btn_back.h = 45;
    s_btn_back.label = "\xB7\xB5\xBB\xD8";
    s_btn_back.bg_color = COLOR_BLUE;
    s_btn_back.press_color = COLOR_CYAN;
    s_btn_back.text_color = COLOR_WHITE;
    s_btn_back.border_color = COLOR_WHITE;
    s_btn_back.state = 0;
    Button_Draw(&s_btn_back);
    StatusBar_Set(SRC_VOICE, 0, "\xD3\xEF\xD2\xF4\xD2\xD1\xCC\xFD\xB5\xBD");
}

/*------------------------------------------------------
 * Guide_ShowPartial - 刷新引导面板里的"已输:______"
 *
 * s_vpart / s_vplen 是语音与触摸共用的 6 位缓冲，未输入的位补 '_'，
 * 用户一眼就能看出还差几位。只重画 204..224 这一条。
 *------------------------------------------------------*/
void Guide_ShowPartial(void)
{
    char shown[8];
    char buf[12];
    uint8_t i;
    for (i = 0; i < 6; i++)
        shown[i] = (i < s_vplen) ? s_vpart[i] : '_';
    shown[6] = 0;
    sprintf(buf, "\xD2\xD1\xCA\xE4:%s", shown);
    LCD_Fill(0, 204, LCD_W - 1, 224, 0x18C3);
    LCD_ShowStringCN(182, 206, buf, COLOR_GREEN, 0x18C3, 2);
}

/*------------------------------------------------------
 * Menu_DrawPickupGuide - 画取件码引导面板（数字键盘 + 删除/重输）
 *
 * 12 个按钮按 4 行 3 列写进全局 s_pg_btns[]：State_Menu 之后要拿它们做
 * 命中测试，所以不能是局部数组。第 10/11 个是"删除/重输"，用黄/红配色
 * 区分危险动作。置 s_overlay = 1，面板显示期间主菜单不响应。
 *------------------------------------------------------*/
void Menu_DrawPickupGuide(void)
{
    static const char *labels[12] = {
        "0","1","2","3","4","5","6","7","8","9","\xC9\xBE\xB3\xFD","\xD6\xD8\xCA\xE4"
    };
    uint8_t i, row, col;
    s_overlay = 1;
    LCD_Clear(0x18C3);
    LCD_ShowStringCN(200, 8, "\xC7\xEB\xCA\xE4\xC8\xEB\xC8\xA1\xBC\xFE\xC2\xEB", COLOR_YELLOW, 0x18C3, 2);
    for (i = 0; i < 12; i++)
    {
        row = (uint8_t)(i / 3);
        col = (uint8_t)(i % 3);
        s_pg_btns[i].x = (uint16_t)(34 + col * 142);
        s_pg_btns[i].y = (uint16_t)(30 + row * 44);
        s_pg_btns[i].w = 128;
        s_pg_btns[i].h = 40;
        s_pg_btns[i].label = labels[i];
        if (i == 10)
        {
            s_pg_btns[i].bg_color    = COLOR_YELLOW;
            s_pg_btns[i].press_color = COLOR_ORANGE;
            s_pg_btns[i].text_color  = COLOR_BLACK;
        }
        else if (i == 11)
        {
            s_pg_btns[i].bg_color    = 0x8000;
            s_pg_btns[i].press_color = COLOR_RED;
            s_pg_btns[i].text_color  = COLOR_WHITE;
        }
        else
        {
            s_pg_btns[i].bg_color    = COLOR_BLUE;
            s_pg_btns[i].press_color = COLOR_CYAN;
            s_pg_btns[i].text_color  = COLOR_WHITE;
        }
        s_pg_btns[i].border_color = COLOR_WHITE;
        s_pg_btns[i].state = 0;
        Button_Draw(&s_pg_btns[i]);
    }
    Guide_ShowPartial();
    LCD_ShowStringCN(20, 228, "0\xB6\xB4" "1\xE7\xDB" "2\xC1\xBD 7\xB9\xD5" "9\xB9\xB4", COLOR_CYAN, 0x18C3, 1);
    LCD_ShowStringCN(150, 228, "\xCB\xB5\xCA\xFD\xD7\xD6\xBB\xF2\xB4\xA5\xC3\xFE\xCA\xE4\xC8\xEB", COLOR_YELLOW, 0x18C3, 1);

    s_btn_back.x = 180; s_btn_back.y = 246;
    s_btn_back.w = 120; s_btn_back.h = 40;
    s_btn_back.label = "\xB7\xB5\xBB\xD8";
    s_btn_back.bg_color = COLOR_BLUE;
    s_btn_back.press_color = COLOR_CYAN;
    s_btn_back.text_color = COLOR_WHITE;
    s_btn_back.border_color = COLOR_WHITE;
    s_btn_back.state = 0;
    Button_Draw(&s_btn_back);
    StatusBar_Set(SRC_VOICE, 0, "\xC7\xEB\xCB\xB5\xBB\xF2\xB4\xA5\xC3\xFE\xCA\xE4\xC8\xEB\xC8\xA1\xBC\xFE\xC2\xEB");
}

/*------------------------------------------------------
 * Menu_DrawAdmin - 管理员页：列出 4 个箱子的取件码与手机号
 *
 * 逐箱用 CodeBox_GetEntry() 读 Flash 码表：有码显示 "Box n: <码>" + 电话，
 * 空箱显示 "Box n: Kong"。数据直接来自 Flash，因此这一页也是"码表有没有
 * 写坏"的直观证据。局部 buf[32] + CodeEntry 都在栈上（ui 任务栈预算）。
 *------------------------------------------------------*/
void Menu_DrawAdmin(void)
{
    uint8_t i;
    CodeEntry e;
    char buf[32];

    s_overlay = 1;
    LCD_Clear(0x0000);

    /* header */
    LCD_Fill(0, 0, LCD_W - 1, 28, 0x3186);
    LCD_ShowStringCN(208, 6, "\xC8\xA1\xBC\xFE\xBC\xC7\xC2\xBC", COLOR_WHITE, 0x3186, 2);

    /* 4 boxes */
    for (i = 0; i < CODEBOX_COUNT; i++)
    {
        uint16_t y = 36 + i * 52;
        LCD_Fill(10, y, LCD_W - 11, y + 48, (i % 2) ? 0x0B6D : 0x0D10);

        if (CodeBox_GetEntry(i + 1, &e))
        {
            /* occupied: show box num + phone + code */
            sprintf(buf, "Box %d: %s", (int)(i + 1), e.code);
            LCD_ShowStringCN(20, y + 6, buf, COLOR_GREEN, (i % 2) ? 0x0B6D : 0x0D10, 2);
            sprintf(buf, "Tel: %s", e.phone);
            LCD_ShowStringCN(20, y + 28, buf, COLOR_YELLOW, (i % 2) ? 0x0B6D : 0x0D10, 2);
        }
        else
        {
            sprintf(buf, "Box %d: Kong", (int)(i + 1));
            LCD_ShowStringCN(20, y + 16, buf, COLOR_GRAY, (i % 2) ? 0x0B6D : 0x0D10, 2);
        }
    }

    /* back button */
    s_btn_admin_back.x = 180; s_btn_admin_back.y = 244;
    s_btn_admin_back.w = 120; s_btn_admin_back.h = 45;
    s_btn_admin_back.label = "\xB7\xB5\xBB\xD8";
    s_btn_admin_back.bg_color = COLOR_BLUE;
    s_btn_admin_back.press_color = COLOR_CYAN;
    s_btn_admin_back.text_color = COLOR_WHITE;
    s_btn_admin_back.border_color = COLOR_WHITE;
    s_btn_admin_back.state = 0;
    Button_Draw(&s_btn_admin_back);
}

/*------------------------------------------------------
 * Menu_Draw - 主界面整屏重绘（每次回到 ST_MENU 都走这里）
 *
 * 顺序：清屏 -> 标题栏 -> 链路徽标 -> 时钟卡 -> 天气卡 -> 取件按钮
 *       -> 语音提示行 -> 状态栏。
 * 同时清 s_overlay / s_pick_pressed：任何覆盖层退出后都必须调它，
 * 只刷局部会残留旧像素。调用者必须已持 m_lcd。
 *------------------------------------------------------*/
void Menu_Draw(void)
{
    s_overlay = 0;
    LCD_Clear(COLOR_BG);

    TitleBar_Draw();
    TitleBar_DrawLink();
    Clock_DrawCard();
    Wx_DrawCard();

    s_pick_pressed = 0;
    PickBtn_Draw(0);

    Menu_DrawVoxHint(0);
    StatusBar_Draw();
}

/*------------------------------------------------------
 * DepositDone_Draw - 投件完成页
 *
 * 成功：绿字 "#箱号" + 黄字取件码，底部只留"返回"；
 * 失败（箱满）：红字"已开门" + s_res_msg。
 * 两种情况都画门状态带（DoorStatus_Draw(132)）和状态栏——门这时还没关，
 * 用户需要在这一页看到"状态:开/关"的实时变化。
 *------------------------------------------------------*/
void DepositDone_Draw(void)
{
    char buf[32];
    LCD_Clear(COLOR_BLACK);

    LCD_Fill(0, 0, LCD_W - 1, 28, 0x3186);
    LCD_ShowStringCN(224, 6, "\xCD\xB6\xBC\xFE", COLOR_WHITE, 0x3186, 2);

    if (s_res_ok)
    {
        sprintf(buf, "#%d", s_res_box);
        LCD_ShowStringCN(202, 48, buf, COLOR_GREEN, COLOR_BLACK, 2);
        sprintf(buf, "%s", s_res_code);
        LCD_ShowStringCN(174, 90, buf, COLOR_YELLOW, COLOR_BLACK, 2);
    }
    else
    {
    LCD_ShowStringCN(216, 70, "\xD2\xD1\xBF\xAA\xC3\xC5", COLOR_RED, COLOR_BLACK, 2);
        LCD_ShowStringCN(216, 110, s_res_msg, COLOR_YELLOW, COLOR_BLACK, 2);
    }

    s_btn_back.x = 180; s_btn_back.y = 220;
    s_btn_back.w = 120; s_btn_back.h = 50;
    s_btn_back.label = "\xB7\xB5\xBB\xD8";
    s_btn_back.bg_color = COLOR_BLUE;
    s_btn_back.press_color = COLOR_CYAN;
    s_btn_back.text_color = COLOR_WHITE;
    s_btn_back.border_color = COLOR_WHITE;
    s_btn_back.state = 0;
    Button_Draw(&s_btn_back);

    DoorStatus_Draw(132);
    StatusBar_Draw();
}

/*------------------------------------------------------
 * PickupDone_Draw - 取件完成页
 *
 * 成功：绿字"n号箱已打开" + 两个按钮（"再取一件"回键盘 / "返回"回菜单）；
 * 失败：红字"取件码无效" + s_res_msg，只有"返回"。
 * 门状态带从 y=92 开始画，所以这一页的状态条比投件页更早出现。
 *------------------------------------------------------*/
void PickupDone_Draw(void)
{
    char buf[32];
    LCD_Clear(COLOR_BLACK);

    LCD_Fill(0, 0, LCD_W - 1, 28, 0x3186);
    LCD_ShowStringCN(224, 6, "\xC8\xA1\xBC\xFE", COLOR_WHITE, 0x3186, 2);

    if (s_res_ok)
    {
        sprintf(buf, "%d\xBA\xC5\xCF\xE4\xD2\xD1\xB4\xF2\xBF\xAA", s_res_box);
        LCD_ShowStringCN(180, 48, buf, COLOR_GREEN, COLOR_BLACK, 2);

        s_btn_continue.x = 60;  s_btn_continue.y = 210;
        s_btn_continue.w = 160; s_btn_continue.h = 50;
        s_btn_continue.label = "\xD4\xD9\xC8\xA1\xD2\xBB\xBC\xFE";
        s_btn_continue.bg_color = COLOR_GREEN;
        s_btn_continue.press_color = COLOR_CYAN;
        s_btn_continue.text_color = COLOR_WHITE;
        s_btn_continue.border_color = COLOR_WHITE;
        s_btn_continue.state = 0;
        Button_Draw(&s_btn_continue);

        s_btn_back.x = 260; s_btn_back.y = 210;
        s_btn_back.w = 160; s_btn_back.h = 50;
        s_btn_back.label = "\xB7\xB5\xBB\xD8";
        s_btn_back.bg_color = COLOR_BLUE;
        s_btn_back.press_color = COLOR_CYAN;
        s_btn_back.text_color = COLOR_WHITE;
        s_btn_back.border_color = COLOR_WHITE;
        s_btn_back.state = 0;
        Button_Draw(&s_btn_back);
    }
    else
    {
        LCD_ShowStringCN(200, 60, "\xC8\xA1\xBC\xFE\xC2\xEB\xCE\xDE\xD0\xA7", COLOR_RED, COLOR_BLACK, 2);
        LCD_ShowStringCN(200, 160, s_res_msg, COLOR_YELLOW, COLOR_BLACK, 2);

        s_btn_back.x = 180; s_btn_back.y = 210;
        s_btn_back.w = 120; s_btn_back.h = 50;
        s_btn_back.label = "\xB7\xB5\xBB\xD8";
        s_btn_back.bg_color = COLOR_BLUE;
        s_btn_back.press_color = COLOR_CYAN;
        s_btn_back.text_color = COLOR_WHITE;
        s_btn_back.border_color = COLOR_WHITE;
        s_btn_back.state = 0;
        Button_Draw(&s_btn_back);
    }

    DoorStatus_Draw(92);
    StatusBar_Draw();
}
