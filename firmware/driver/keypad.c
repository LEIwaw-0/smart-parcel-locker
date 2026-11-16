/******************************************************
**  keypad.c - on-screen 6-digit numeric keypad widget
**
**  Depends on button.c / lcd.c. Buttons are drawn into a
**  static array and scanned with Button_Scan.
******************************************************/
#include "keypad.h"
#include "lcd.h"
#include <string.h>

/* 布局常量(480x320横屏) * 标题(24)+提示(16)+输入格(40)=80; 按键从y=88开始。 * 5行*36高+4*4间距=196; 结束于92+196=288。状态栏在296。 */
#define KP_TITLE_H     24
#define KP_PROMPT_H    16
#define KP_CELL_W      44
#define KP_CELL_H      40
#define KP_CELL_GAP    10
#define KP_CELL_Y      (KP_TITLE_H + KP_PROMPT_H + 4)
/* 6个输入格: 总宽=6*44+5*10=314; 居中在(480-314)/2=83 */
#define KP_CELL_X0     83

#define KP_BTN_W       72
#define KP_BTN_H       36
#define KP_BTN_GAP_X   10
#define KP_BTN_GAP_Y   4
#define KP_BTN_Y0      (KP_CELL_Y + KP_CELL_H + 8)
/* 4列: 4*72+3*10=318; 居中在(480-318)/2=81 */
#define KP_BTN_X0      81

/* 13 buttons: '1'..'9','<'(back),'0','重输','确认'(spans 3 cols) */
#define KP_N_BTNS  13

static Button_t s_btns[KP_N_BTNS];
static char     s_digits[KP_DIGITS + 1];
static uint8_t  s_count = 0;
static char     s_title[24];
static char     s_prompt[32];

/* 绘制6个输入格及当前数字。 */
/*------------------------------------------------------
 * Kp_DrawCells - 重画 6 个输入格（已输入显示数字，未输入显示 '_'）
 *
 * 已输入的格子用蓝底白字，空位用黑底灰字，最后一个空位相当于光标。
 * 只在数字位发生变化时调用（按键 / 语音注入 / 清空），不是每帧刷新，
 * 否则 6 个格子的重绘会成为 SPI 上的常态负担。
 *------------------------------------------------------*/
static void Kp_DrawCells(void)
{
    uint8_t i;
    uint16_t x = KP_CELL_X0;
    for (i = 0; i < KP_DIGITS; i++)
    {
        uint16_t fc, bc;
        if (i < s_count)
        {
            fc = COLOR_WHITE;
            bc = COLOR_BLUE;
        }
        else
        {
            fc = COLOR_GRAY;
            bc = COLOR_BLACK;
        }
        LCD_Fill(x, KP_CELL_Y, x + KP_CELL_W - 1, KP_CELL_Y + KP_CELL_H - 1, bc);
        LCD_DrawRect(x, KP_CELL_Y, x + KP_CELL_W - 1, KP_CELL_Y + KP_CELL_H - 1, COLOR_WHITE);
        if (i < s_count)
        {
            char ch[2] = {s_digits[i], 0};
            LCD_ShowString(x + (KP_CELL_W - 12) / 2,
                           KP_CELL_Y + (KP_CELL_H - 16) / 2,
                           ch, fc, bc, 2);
        }
        else
        {
            /* 下一格的光标 */
            LCD_ShowString(x + (KP_CELL_W - 12) / 2,
                           KP_CELL_Y + (KP_CELL_H - 16) / 2,
                           "_", fc, bc, 2);
        }
        x = (uint16_t)(x + KP_CELL_W + KP_CELL_GAP);
    }
}

/* 5 rows: 1 2 3 | 4 5 6 | 7 8 9 | < 0 重输 | 确认(full width) */
/*------------------------------------------------------
 * Kp_SetupBtns - 计算 13 个按钮的几何与配色（含跨 3 列的确认键）
 *
 * 布局：3 列 x 4 行放 1..9 / '<' / 0 / 重输，第 5 行是跨 3 列的"确认"。
 * 配色分工：数字蓝、退格黄、重输橙、确认绿——危险动作靠颜色区分，
 * 与界面其它地方的用色规则一致。
 * 只填全局 s_btns[]，不画；绘制由 Keypad_Begin 统一完成。
 *------------------------------------------------------*/
static void Kp_SetupBtns(void)
{
    static const char *labels[KP_N_BTNS] = {
        "1","2","3","4","5","6","7","8","9","<","0","\xD6\xD8\xCA\xE4","\xC8\xB7\xC8\xCF"
    };
    uint8_t i, row, col;
    for (i = 0; i < KP_N_BTNS; i++)
    {
        row = (uint8_t)(i / 3);
        col = (uint8_t)(i % 3);
        s_btns[i].x = (uint16_t)(KP_BTN_X0 + col * (KP_BTN_W + KP_BTN_GAP_X));
        s_btns[i].y = (uint16_t)(KP_BTN_Y0 + row * (KP_BTN_H + KP_BTN_GAP_Y));
        s_btns[i].w = KP_BTN_W;
        s_btns[i].h = KP_BTN_H;
        s_btns[i].label = labels[i];
        if (i == 9) /* 退格(<) */
        {
            s_btns[i].bg_color     = COLOR_YELLOW;
            s_btns[i].press_color  = COLOR_ORANGE;
            s_btns[i].text_color   = COLOR_BLACK;
            s_btns[i].border_color = COLOR_WHITE;
        }
        else if (i == 11) /* 重输 */
        {
            s_btns[i].bg_color     = COLOR_ORANGE;
            s_btns[i].press_color  = COLOR_YELLOW;
            s_btns[i].text_color   = COLOR_BLACK;
            s_btns[i].border_color = COLOR_WHITE;
        }
        else if (i == 12) /* 确认 (spans 3 columns) */
        {
            s_btns[i].x            = KP_BTN_X0;
            s_btns[i].w            = (uint16_t)(3 * KP_BTN_W + 2 * KP_BTN_GAP_X);
            s_btns[i].bg_color     = COLOR_GREEN;
            s_btns[i].press_color  = COLOR_CYAN;
            s_btns[i].text_color   = COLOR_BLACK;
            s_btns[i].border_color = COLOR_WHITE;
        }
        else /* 数字 */
        {
            s_btns[i].bg_color     = COLOR_BLUE;
            s_btns[i].press_color  = COLOR_CYAN;
            s_btns[i].text_color   = COLOR_WHITE;
            s_btns[i].border_color = COLOR_WHITE;
        }
        s_btns[i].state = 0;
    }
}

/* 标题栏中的取消按钮(右上角)。 */
static Button_t s_cancel_btn;

/*------------------------------------------------------
 * Keypad_Begin - 进入键盘页：清缓冲、摆按钮、整屏绘制
 *
 * title/prompt 传 NULL 时有默认文案。顺序：拷标题/提示 -> 清输入缓冲 ->
 * 布局 13 个按钮 -> 清屏 -> 画标题栏 + 右上角"取消" -> 提示行 ->
 * 6 个输入格 -> 13 个按钮。调用者必须已持 m_lcd（都在 ui 任务上下文）。
 *------------------------------------------------------*/
void Keypad_Begin(const char *title, const char *prompt)
{
    uint8_t i;

    strncpy(s_title, title ? title : "INPUT", sizeof(s_title) - 1);
    s_title[sizeof(s_title) - 1] = 0;
    strncpy(s_prompt, prompt ? prompt : "Enter 6 digits", sizeof(s_prompt) - 1);
    s_prompt[sizeof(s_prompt) - 1] = 0;

    s_count = 0;
    memset(s_digits, 0, sizeof(s_digits));

    Kp_SetupBtns();

    LCD_Clear(COLOR_BLACK);

    /* 标题栏 */
    LCD_Fill(0, 0, LCD_W - 1, KP_TITLE_H - 1, 0x3186);
    LCD_ShowStringCN(8, 4, s_title, COLOR_WHITE, 0x3186, 1);

    /* 取消按钮(标题栏右上角) */
    s_cancel_btn.x = (uint16_t)(LCD_W - 100);
    s_cancel_btn.y = 4;
    s_cancel_btn.w = 92;
    s_cancel_btn.h = 24;
    s_cancel_btn.label = "\xC8\xA1\xCF\xFB";
    s_cancel_btn.bg_color = COLOR_RED;
    s_cancel_btn.press_color = COLOR_YELLOW;
    s_cancel_btn.text_color = COLOR_WHITE;
    s_cancel_btn.border_color = COLOR_WHITE;
    s_cancel_btn.state = 0;
    Button_Draw(&s_cancel_btn);

    /* 提示 */
    LCD_ShowStringCN(8, KP_TITLE_H + 2, s_prompt, COLOR_CYAN, COLOR_BLACK, 1);

    /* 输入格 */
    Kp_DrawCells();

    /* 键盘按键 */
    for (i = 0; i < KP_N_BTNS; i++)
        Button_Draw(&s_btns[i]);
}

/*------------------------------------------------------
 * Keypad_Scan - 用一次触摸采样驱动键盘，返回本次的结果
 *
 * 返回：KP_CANCEL（取消）/ KP_DONE（6 位输满且按了确认）/ KP_NONE（其它）。
 * 顺序：取消键优先 -> 13 个按钮。确认键在位数不足时只重画输入格（视觉上
 * "闪一下"，表示还差几位）；退格/重输/数字都直接改 s_digits 再重绘。
 * 数字键的编码必须与 Kp_SetupBtns 的标签顺序严格对应：
 *   i = 0..8 -> '1'..'9'，i = 9 -> 退格，i = 10 -> '0'，11 重输，12 确认。
 *------------------------------------------------------*/
KpResult Keypad_Scan(uint8_t touch_down, uint16_t tx, uint16_t ty, char out[KP_DIGITS + 1])
{
    uint8_t i;

    /* 取消键优先 */
    if (Button_Scan(&s_cancel_btn, touch_down, tx, ty))
        return KP_CANCEL;

    for (i = 0; i < KP_N_BTNS; i++)
    {
        if (Button_Scan(&s_btns[i], touch_down, tx, ty))
        {
            if (i == 12)   /* 确认 */
            {
                if (s_count == KP_DIGITS)
                {
                    memcpy(out, s_digits, KP_DIGITS);
                    out[KP_DIGITS] = 0;
                    return KP_DONE;
                }
                /* 位数不足: 闪烁空格 */
                Kp_DrawCells();
            }
            else if (i == 11)   /* 重输 */
            {
                s_count = 0;
                memset(s_digits, 0, sizeof(s_digits));
                Kp_DrawCells();
            }
            else if (i == 9)   /* 退格(<) */
            {
                if (s_count > 0)
                {
                    s_count--;
                    s_digits[s_count] = 0;
                    Kp_DrawCells();
                }
            }
            else   /* 数字0..9 */
            {
                char d;
                if (i == 10)      d = '0';
                else              d = (char)('1' + i);  /* i=0..8 -> '1'..'9' */

                if (s_count < KP_DIGITS)
                {
                    s_digits[s_count++] = d;
                    Kp_DrawCells();
                }
            }
            return KP_NONE;
        }
    }
    return KP_NONE;
}

/*------------------------------------------------------
 * Keypad_Count - 当前已输入的位数（0..KP_DIGITS）
 *
 * 给"输满自动复述"之类的判断用；纯读，不改任何状态。
 *------------------------------------------------------*/
uint8_t Keypad_Count(void)
{
    return s_count;
}

/* 从外部来源(如语音识别)注入一位数字。 */
/*------------------------------------------------------
 * Keypad_InjectDigit - 从外部来源（语音识别）注入一位数字
 *
 * 与触摸输入共用同一个缓冲 s_digits，所以语音与触摸可以混着输；
 * 非 '0'..'9' 或已满返回 0，成功返回 1 并重绘输入格。
 *------------------------------------------------------*/
uint8_t Keypad_InjectDigit(char d)
{
    if (s_count >= KP_DIGITS) return 0;
    if (d < '0' || d > '9') return 0;
    s_digits[s_count++] = d;
    Kp_DrawCells();
    return 1;
}

/* 清除所有已输入数字。 */
/*------------------------------------------------------
 * Keypad_ClearAll - 清空 6 位缓冲并重绘
 *
 * 语音"撤销整码"、确认失败后重输等场景都调它。只动缓冲与显示，
 * 不改变当前屏幕状态（状态机切换由调用方负责）。
 *------------------------------------------------------*/
void Keypad_ClearAll(void)
{
    s_count = 0;
    memset(s_digits, 0, sizeof(s_digits));
    Kp_DrawCells();
}

/* 6位数字已输入满返回1。 */
/*------------------------------------------------------
 * Keypad_IsFull - 6 位是否已输满（1 = 满）
 *
 * 取件页用它触发"自动复述取件码"，省掉用户再按一次确认。
 *------------------------------------------------------*/
uint8_t Keypad_IsFull(void)
{
    return (s_count >= KP_DIGITS) ? 1 : 0;
}

/* 将当前缓冲区复制到out[7]; 返回位数。 */
/*------------------------------------------------------
 * Keypad_GetCode - 把当前缓冲拷给调用方（7 字节，含结尾 0）
 *
 * 返回实际位数（0..KP_DIGITS）。out 可为 NULL（只问位数）。
 * 即使没输满也会拷贝（后面补 0），所以调用方应先用返回值或
 * Keypad_IsFull() 判断再拿去查表。
 *------------------------------------------------------*/
uint8_t Keypad_GetCode(char out[KP_DIGITS + 1])
{
    if (out)
    {
        memcpy(out, s_digits, KP_DIGITS);
        out[KP_DIGITS] = 0;
    }
    return s_count;
}
