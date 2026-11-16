/******************************************************
**  Touch button widget for the 4 inch SPI LCD.
**  Depends on lcd.c (LCD_Fill/DrawRect/ShowString).
******************************************************/
#include "button.h"
#include <string.h>

#define BTN_CHAR_W  12   /* 5x7 font * 2 */
#define BTN_CHAR_H  16

/* point-in-rectangle test */
/*------------------------------------------------------
 * Btn_InRect - 命中测试：坐标是否落在按钮矩形内
 *
 * 左闭右开（x < x+w），避免相邻按钮在边界那一列"同时命中"。
 * 纯计算，不画、不改状态。
 *------------------------------------------------------*/
static uint8_t Btn_InRect(Button_t *b, uint16_t x, uint16_t y)
{
    return (x >= b->x && x < b->x + b->w &&
            y >= b->y && y < b->y + b->h) ? 1 : 0;
}

/* render the button body, border and centered label */
/*------------------------------------------------------
 * Btn_Render - 按当前状态把按钮整体重画一遍
 *
 * 画三层：底色（按下色/常态色）-> 边框 -> 居中的标签。标签宽度用
 * LCD_StringCN_Width() 现算（GBK 汉字 16px 宽、ASCII 12px 宽，行高统一 16），
 * 所以"中文+英文混排"也能居中。
 * 调用者必须已持有 m_lcd（它在 ui 任务里、或由 Button_Draw 间接调用）。
 *------------------------------------------------------*/
static void Btn_Render(Button_t *b)
{
    uint16_t fill = b->state ? b->press_color : b->bg_color;
    uint16_t x2   = (uint16_t)(b->x + b->w - 1);
    uint16_t y2   = (uint16_t)(b->y + b->h - 1);

    LCD_Fill(b->x, b->y, x2, y2, fill);
    LCD_DrawRect(b->x, b->y, x2, y2, b->border_color);

    if (b->label)
    {
        /* All glyphs share a 16px line height: GBK chars 16 wide,
           ASCII 12 wide at size 2. */
        uint16_t len = LCD_StringCN_Width(b->label, 2);
        uint16_t tx  = (uint16_t)(b->x + (b->w - len) / 2);
        uint16_t ty  = (uint16_t)(b->y + (b->h - 16) / 2);
        LCD_ShowStringCN(tx, ty, b->label, b->text_color, fill, 2);
    }
}

/*------------------------------------------------------
 * Button_Draw - 对外接口：把按钮画出来（初始绘制/重绘）
 *
 * 等价于一次 Btn_Render()，保留这层是为了让上层代码读起来是"画按钮"
 * 而不是"碰内部渲染函数"。同样要求调用者已持 m_lcd。
 *------------------------------------------------------*/
void Button_Draw(Button_t *b)
{
    Btn_Render(b);
}

/*------------------------------------------------------
 * Button_Scan - 用一次触摸采样推进按钮状态机
 *
 * touch_down = 1 且坐标在框内：进入按下态，变色重绘。
 * 其余情况（抬起 / 手指滑出）：从按下态回弹并重绘；若是"在按钮上抬起"
 * 则返回 1，代表一次完整点击。
 *
 * 这是纯状态机 + 立即重绘，没有自己的定时器：采样节奏由 touch 任务决定，
 * 而调用发生在 ui 任务（持 m_lcd）里，所以不会和别人抢屏。
 *------------------------------------------------------*/
uint8_t Button_Scan(Button_t *b, uint8_t touch_down, uint16_t tx, uint16_t ty)
{
    uint8_t click = 0;

    if (touch_down && Btn_InRect(b, tx, ty))
    {
        if (!b->state) { b->state = 1; Btn_Render(b); }
    }
    else
    {
        /* finger up, or moved outside: release */
        if (b->state)
        {
            if (!touch_down) click = 1;   /* lifted on button = click */
            b->state = 0;
            Btn_Render(b);
        }
    }
    return click;
}
