/******************************************************
**  app_cloud.c - TCP link to the locker server (port 8090).
**
**  Split out of the monolithic main.c; the parsing is unchanged.  Only
**  the transport moved: every uplink line is posted to the link task
**  instead of being written to the ESP8266 from here, and the door mask
**  now comes from the door task's g_door_fb snapshot.
******************************************************/
#include "app_cloud.h"
#include "app_ctx.h"
#include "app_rtos.h"
#include "app_door.h"     /* DoOpenBox */
#include "app_ui.h"       /* StatusBar_Set, PickupDone_Draw */
#include "app_voice.h"    /* Chat_HandleResponse */
#include "codebox.h"
#include "esp8266.h"
#include "lock.h"
#include <stdio.h>
#include <string.h>

/*------------------------------------------------------
 * Cloud_Queue - 把一行上行文本交给 link 任务（非阻塞）
 *
 * 只是 App_LinkPost() 的语义包装：调用方（ui 任务）不需要知道 ESP8266
 * 是否在线、q_link 还剩几个槽位。真正的发送由 link 任务在 TCP 建立后
 * 完成；队列满时这一行会被丢弃并计数，串口日志里有痕迹。
 *------------------------------------------------------*/
void Cloud_Queue(const char *line)
{
    App_LinkPost(line);
}

/*------------------------------------------------------
 * Cloud_SendStatus - 组一行 STATUS 报文并投递
 *
 * 格式：STATUS <占用位掩码> <门开位掩码> 1:<码>|2:<码>|3:<码>|4:<码>
 *   - 占用位：CodeBox_GetEntry() 命中的箱子按 bit(i-1) 置 1，空格子打印
 *     "------"
 *   - 门磁位：直接用 door 任务发布的 g_door_fb 快照；PCF8574 读失败时该位
 *     保持 0（按"关"处理，宁可不报也不误报门开）
 *
 * line[160] + snap[80] 都在栈上，是 ui 任务 4KB 栈预算里的一部分。
 *------------------------------------------------------*/
static void Cloud_SendStatus(void)
{
    char line[160];
    char snap[80];
    char cbuf[8];
    uint8_t i, o = 0, occ = 0, door = 0;
    CodeEntry e;

    for (i = 1; i <= BOX_COUNT; i++)
    {
        if (CodeBox_GetEntry(i, &e))
        {
            occ |= (uint8_t)(1u << (i - 1));
            memcpy(cbuf, e.code, CODE_LEN);
            cbuf[CODE_LEN] = 0;
        }
        else
        {
            strcpy(cbuf, "------");
        }
        /* 门磁: 1=开. I2C读失败按“关”处理, 避免误报门开 */
        if ((g_door_fb >> (i - 1)) & 1u) door |= (uint8_t)(1u << (i - 1));
        if (i > 1) snap[o++] = '|';
        o += (uint8_t)sprintf(snap + o, "%d:%s", (int)i, cbuf);
    }
    snap[o] = 0;
    sprintf(line, "STATUS %d %d %s", (int)occ, (int)door, snap);
    Cloud_Queue(line);
    printf("[CLOUD] %s\r\n", line);
}

/*------------------------------------------------------
 * Cloud_RemoteOpen - 云端远程开箱（OPEN / UNLOCK 的落地动作）
 *
 * 顺序：先填好 UI 结果 → DoOpenBox()（关背光、投 q_door、等继电器稳定、
 * 重初始化 LCD）→ 状态栏写"已开锁" → 退出对话与遮罩 → 切到取件完成页。
 *
 * flow 参数传 3 表示"远程开箱"而不是投件(1)/取件(2)，所以后续的
 * EV_DOOR_DONE 会走到 Ui_DoorDone() 的 else 分支：不释放取件码，
 * 只确认门已关。
 *------------------------------------------------------*/
static void Cloud_RemoteOpen(uint8_t box)
{
    s_res_box  = box;
    s_res_ok   = 1;
    DoOpenBox(box, SRC_TOUCH, 3);
    StatusBar_Set(SRC_TOUCH, box, "\xD2\xD1\xBF\xAA\xCB\xF8");   /* 已开锁: all glyphs in HZFont */
    s_overlay   = 0;
    s_chat_mode = 0;
    s_state = ST_PICKUP_DONE;
    PickupDone_Draw();
    printf("[CLOUD] remote open box %d\r\n", (int)box);
}

/*------------------------------------------------------
 * Cloud_HandleLine - 云端下行行分发（在 ui 任务里执行）
 *
 * 认四种前缀，其余一律打印后忽略：
 *   AI:            对话模式下的回复 -> Chat_HandleResponse()（非对话模式丢弃）
 *   OPEN n / UNLOCK n   远程开箱 -> Cloud_RemoteOpen()
 *   SET n xxxxxx   直接写入取件码（必须正好 6 位）-> CodeBox_DirectSet()
 *   CLEAR n        清空该箱码 -> CodeBox_Clear()
 *
 * 箱号逐位解析后校验 1..BOX_COUNT，越界只打印不动作——下行数据不可信。
 *------------------------------------------------------*/
void Cloud_HandleLine(const char *line)
{
    const char *p;
    uint8_t kind;      /* 1=OPEN/UNLOCK, 2=SET, 3=CLEAR */
    int b = 0;

    if (strncmp(line, "AI:", 3) == 0)
    {
        if (s_chat_mode) Chat_HandleResponse(line);
        return;
    }
    if (strncmp(line, "OPEN ", 5) == 0)        { p = line + 5; kind = 1; }
    else if (strncmp(line, "UNLOCK ", 7) == 0) { p = line + 7; kind = 1; }
    else if (strncmp(line, "SET ", 4) == 0)    { p = line + 4; kind = 2; }
    else if (strncmp(line, "CLEAR ", 6) == 0)  { p = line + 6; kind = 3; }
    else { printf("[CLOUD] unknown downlink: %s\r\n", line); return; }

    while (*p >= '0' && *p <= '9') { b = b * 10 + (*p - '0'); p++; }
    if (b < 1 || b > BOX_COUNT) { printf("[CLOUD] bad box: %s\r\n", line); return; }

    if (kind == 2)
    {
        char code[8];
        uint8_t n = 0, i;
        uint8_t cb[CODE_LEN];
        while (*p == ' ') p++;
        while (*p && *p != ' ' && n < CODE_LEN) code[n++] = *p++;
        code[n] = 0;
        if (n != CODE_LEN) { printf("[CLOUD] SET bad code: %s\r\n", line); return; }
        for (i = 0; i < CODE_LEN; i++) cb[i] = (uint8_t)code[i];
        CodeBox_DirectSet((uint8_t)b, cb);
        printf("[CLOUD] SET box %d code %s\r\n", b, code);
        return;
    }
    if (kind == 3)
    {
        CodeBox_Clear((uint8_t)b);
        printf("[CLOUD] CLEAR box %d\r\n", b);
        return;
    }
    Cloud_RemoteOpen((uint8_t)b);
}

/*------------------------------------------------------
 * Cloud_StatusTick - 2s 心跳：决定"这一刻能不能发 STATUS"
 *
 * 由 ui 任务的截止时间处理段调用。三种情况直接返回：
 *   对话中 / 有对话占用链路（s_chat_mode、g_chat_busy）-> 不许插话
 *   链路未连（g_link_up = 0）
 *   链路正被借去抓天气（g_link_fetch = 1）-> 别往 q_link 里堆无效行
 *
 * HELLO 不在这里发：link 任务在链路上升沿自己发，抢在排队数据之前。
 *------------------------------------------------------*/
void Cloud_StatusTick(void)
{
    if (s_chat_mode || g_chat_busy) return;
    if (!g_link_up) return;
    if (g_link_fetch) return;   /* the link is borrowed: do not spam q_link */
    Cloud_SendStatus();
}
