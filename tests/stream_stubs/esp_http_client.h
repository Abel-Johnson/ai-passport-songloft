#pragma once
#include <stdbool.h>
typedef void *esp_http_client_handle_t;
int esp_http_client_read(void *h, char *buf, int n);
bool esp_http_client_is_complete_data_received(void *h);
#define ESP_ERR_HTTP_EAGAIN 0x7007
