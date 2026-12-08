#include "uart.h"
#include "config.h"
#include "driver/uart.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "uart";

void uart_init(void)
{
    uart_config_t cfg = {
        .baud_rate  = 9600,   /* 与 STM32 侧一致（原 LD3320 就是 9600） */
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(STM32_UART_NUM, 256, 256, 0, NULL, 0);
    uart_param_config(STM32_UART_NUM, &cfg);
    uart_set_pin(STM32_UART_NUM, STM32_TX_PIN, STM32_RX_PIN,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    ESP_LOGI(TAG, "uart init done (UART%d, TX=%d RX=%d)",
             STM32_UART_NUM, STM32_TX_PIN, STM32_RX_PIN);
}

void uart_send_line(const char *line)
{
    uart_write_bytes(STM32_UART_NUM, line, strlen(line));
    uart_write_bytes(STM32_UART_NUM, "\n", 1);
}

void uart_rx_flush(void)
{
    uart_flush_input(STM32_UART_NUM);
}

int uart_read_line(char *buf, int max_len, int timeout_ms)
{
    int len = 0;
    int waited = 0;
    buf[0] = 0;

    while (waited < timeout_ms) {
        uint8_t c;
        int r = uart_read_bytes(STM32_UART_NUM, &c, 1, pdMS_TO_TICKS(20));
        if (r == 1) {
            if (c == '\n') {
                buf[len] = 0;
                return len;
            }
            if (c != '\r' && len < max_len - 1) {
                buf[len++] = (char)c;
            }
        } else {
            waited += 20;
            /* 已经收到一部分但对方不发了，就当一行结束 */
            if (len > 0) {
                buf[len] = 0;
                return len;
            }
        }
    }
    buf[len] = 0;
    return len > 0 ? len : -1;
}
