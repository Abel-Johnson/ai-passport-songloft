#pragma once
#include "night.h"
#include "esp_http_client.h"

void draw(const Night *n, int battery, int64_t now);
void network_worker(void *unused);
bool cancelled(void);
Request next_request(void);
void report(const Result *result);
int output_volume(void);
int output_gain(void);
Status stream(esp_http_client_handle_t http, Request job, int *elapsed);
