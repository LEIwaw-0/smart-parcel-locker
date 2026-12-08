idf_component_register(SRCS "main.c" "wifi.c" "llm.c" "xf_auth.c" "asr.c" "tts.c" "audio.c" "dialog.c" "uart.c" "weather.c"
                       INCLUDE_DIRS "."
                       EMBED_FILES "test_pcm.bin"
                       REQUIRES esp_wifi esp_event esp_netif esp_http_client tcp_transport
                                 json nvs_flash mbedtls esp_driver_i2s esp-tls esp_driver_uart)
