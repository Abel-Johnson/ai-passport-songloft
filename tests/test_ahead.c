// Deterministic single-producer/single-consumer stress test for the MP3 cache.
#include "ahead.h"
#include "player.h"
#include "freertos/task.h"
#include <assert.h>
#include <stdio.h>
#include <pthread.h>
#include <time.h>
#include "esp_timer.h"

typedef struct {
    int size, position, max_read, timeouts;
    bool failed;
} Response;

static atomic_bool cancel;
static pthread_t worker;
static int64_t clock_us;
static Ahead *starved;

int64_t esp_timer_get_time(void) {
    return clock_us;
}

void vTaskDelay(int ms) {
    // Simulate incremental network recovery in the single-threaded test.
    if (starved) {
        int i = atomic_load(&starved->head);
        assert(i < PREROLL);
        starved->sizes[i] = 1;
        starved->chunks[i][0] = (unsigned char)i;
        atomic_store(&starved->head, i + 1);
        return;
    }
    struct timespec t = {0, ms * 1000000};
    nanosleep(&t, NULL);
}

bool cancelled(void) { return atomic_load(&cancel); }

static unsigned char pattern(int i) { return (unsigned char)(i * 31 + i / 256); }

int esp_http_client_read(void *ctx, char *buf, int len) {
    Response *r = ctx;
    assert(len > 0 && len <= CHUNK);
    if (r->timeouts > 0) {
        clock_us += 250000;
        --r->timeouts;
        return -ESP_ERR_HTTP_EAGAIN;
    }
    if (len > r->max_read)
        len = r->max_read;
    if (len > r->size - r->position)
        len = r->size - r->position;
    for (int j = 0; j < len; ++j)
        buf[j] = (char)pattern(r->position++);
    return len;
}

bool esp_http_client_is_complete_data_received(void *ctx) {
    Response *r = ctx;
    return !r->failed && r->position == r->size;
}

static void *run_worker(void *ctx) {
    ahead_fetch(ctx);
    return NULL;
}

static void check_transfer(int bytes, int chunk, bool failure) {
    Response r = {bytes, 0, chunk, 3, failure};
    Ahead a;
    ahead_init(&a, &r);
    assert(pthread_create(&worker, NULL, run_worker, &a) == 0);
    unsigned char out[1500];
    int offset = 0;
    for (;;) {
        int cap = 1 + (offset + 9) % 1500;
        int n = ahead_read(&a, out, cap);
        if (n <= 0) {
            assert(n == (failure ? -1 : 0));
            break;
        }
        assert(n <= cap && n <= chunk);
        for (int i = 0; i < n; ++i)
            assert(out[i] == pattern(offset++));
    }
    ahead_stop(&a);
    assert(pthread_join(worker, NULL) == 0);
    assert(offset == bytes && r.position == bytes && r.timeouts == 0);
}

// A short final tail must drain without waiting for another pre-roll.
static void check_tail(void) {
    Ahead a;
    ahead_init(&a, NULL);
    a.primed = true;
    unsigned char b = 0;
    // Publish a short tail and EOF together, like a short track after ID3.
    a.sizes[0] = 1;
    a.chunks[0][0] = 42;
    atomic_store(&a.head, 1);
    atomic_store(&a.done, true);
    assert(ahead_read(&a, &b, 1) == 1 && b == 42);
    assert(ahead_read(&a, &b, 1) == 0 && a.stalls == 0);
}

static void check_recovery(void) {
    Ahead a;
    ahead_init(&a, NULL);
    a.primed = true;
    starved = &a;
    unsigned char b = 255;
    assert(ahead_read(&a, &b, 1) == 1 && b == 0);
    assert(a.stalls == 1 && atomic_load(&a.head) == PREROLL);
    starved = NULL;
    Response r = {.timeouts = 50};
    clock_us = 1;
    ahead_init(&a, &r);
    ahead_fetch(&a);
    assert(atomic_load(&a.done) && a.failed);
    assert(clock_us == 6000001 && ahead_read(&a, &b, 1) == -1);
}

int main(void) {
    check_recovery();
    check_tail();
    check_transfer(0, 13, false);
    check_transfer(6, 1, false);
    check_transfer(200001, 1024, false);
    check_transfer(8579, 53, false);
    check_transfer(3001, 229, true);
    Response r = {.size = 50000, .max_read = CHUNK};
    Ahead a;
    ahead_init(&a, &r);
    assert(pthread_create(&worker, NULL, run_worker, &a) == 0);
    for (int i = 0; i < 500 && atomic_load(&a.head) != SLOTS - 1; ++i)
        vTaskDelay(1);
    assert(atomic_load(&a.head) == SLOTS - 1);
    atomic_store(&cancel, true);
    unsigned char buf[2];
    assert(ahead_read(&a, buf, 2) < 0);
    ahead_stop(&a);
    assert(pthread_join(worker, NULL) == 0);
    assert(r.position == (SLOTS - 1) * CHUNK);
    puts("Songloft prefetch: wrap, partial reads, EOF, timeouts, truncation and cancellation PASS");
}
