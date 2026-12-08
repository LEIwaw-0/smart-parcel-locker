#ifndef UART_H
#define UART_H

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化到 STM32 的串口（TX/RX 在 config.h）。 */
void uart_init(void);

/* 给 STM32 发一行指令（自动补 \n）。 */
void uart_send_line(const char *line);

/* 读一行 STM32 的回传（以 \n 结尾，去掉 \r）。
 * 返回读到的字节数；超时无数据返回 -1。 */
int uart_read_line(char *buf, int max_len, int timeout_ms);

/* 清空接收缓冲（发指令前调用，避免读到上一条的残留）。 */
void uart_rx_flush(void);

#ifdef __cplusplus
}
#endif

#endif
