#ifndef __APP_FLOW_H
#define __APP_FLOW_H

/******************************************************
**  app_flow.h - the user-facing flows driven by the state machine.
**
**  Each State_*() handler consumes one debounced touch sample
**  (td_held + last touch point) and advances s_state.  main() only
**  dispatches on s_state and the Voice_*() helpers call back into
**  these handlers when a voice command is equivalent to a touch.
******************************************************/
#include "app_config.h"

void State_Admin(uint8_t td_held, uint16_t lx, uint16_t ly);
void State_Menu(uint8_t td_held, uint16_t lx, uint16_t ly);
void State_DepositKeypad(uint8_t td_held, uint16_t lx, uint16_t ly);
void State_PickupKeypad(uint8_t td_held, uint16_t lx, uint16_t ly);
void State_DoneBack(uint8_t td_held, uint16_t lx, uint16_t ly);

/* pickup-keypad helpers also reachable from the voice path */
void Kpad_AnnounceConfirm(void);
void Kpad_DoPickup(void);

/* 语音专用：直接按 6 位码取件（不经过键盘缓冲、不把码画到当前页面） */
void Kpad_DoPickupByCode(const char *code6, uint8_t quiet);

/* 语音模块（ESP32）自己会播报取件结果，此时把 STM32 的 SYN6288 压住，
 * 避免两个喇叭同时说话听不清。触摸/键盘流程保持 0（照常出声）。 */
extern uint8_t g_pickup_quiet;

#endif /* __APP_FLOW_H */
