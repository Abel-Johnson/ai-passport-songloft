#pragma once
#include "esp_http_client.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

// One producer, one consumer. Slots are reused only after the previous
// contents have been copied out. One empty slot distinguishes empty/full.
// At 128 kbps, eight full chunks give 512 ms of runway, twelve give 768 ms.
enum { CHUNK = 1024, SLOTS = 13, PREROLL = 8 };
typedef struct {
    esp_http_client_handle_t http;
    unsigned char chunks[SLOTS][CHUNK];
    int sizes[SLOTS];
    atomic_int head, tail;
    atomic_bool stop, done;
    bool failed; // published by done, read only after draining
    bool primed; // remaining fields belong to the decoder
    int offset, stalls;
} Ahead;

void ahead_init(Ahead *a, esp_http_client_handle_t http);
void ahead_fetch(void *context);
int ahead_read(Ahead *a, unsigned char *dst, int limit);
void ahead_stop(Ahead *a);
