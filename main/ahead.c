#include "ahead.h"
#include "player.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

void ahead_init(Ahead *a, esp_http_client_handle_t http) {
    a->http = http;
    atomic_init(&a->head, 0);
    atomic_init(&a->tail, 0);
    atomic_init(&a->done, false);
    atomic_init(&a->stop, false);
    a->offset = a->stalls = 0;
    a->failed = a->primed = false;
}

// Only this task touches the HTTP client between task start and done.
// Retry brief silences without spending the full metadata timeout on a
// single stalled socket read. Never count time spent waiting for queue space.
void ahead_fetch(void *context) {
    Ahead *a = context;
    int head = 0;
    int64_t waiting = 0;
    while (!atomic_load(&a->stop)) {
        int next = (head + 1) % SLOTS;
        if (next == atomic_load(&a->tail)) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!waiting)
            waiting = esp_timer_get_time();
        int n = esp_http_client_read(a->http, (char *)a->chunks[head], CHUNK);
        if (n == -ESP_ERR_HTTP_EAGAIN && esp_timer_get_time() - waiting < 6000000)
            continue;
        if (n <= 0) {
            a->failed = n < 0 || !esp_http_client_is_complete_data_received(a->http);
            break;
        }
        waiting = 0;
        a->sizes[head] = n;
        atomic_store(&a->head, next);
        head = next;
    }
    // Last access to shared state. The owner can now clean up the client.
    atomic_store(&a->done, true);
    vTaskDelete(NULL);
}

int ahead_read(Ahead *a, unsigned char *dst, int limit) {
    if (limit <= 0)
        return -1;
    int tail = atomic_load(&a->tail);
    while (!cancelled()) {
        // Observe completion first to include the final published chunk.
        bool done = atomic_load(&a->done);
        int ready = (atomic_load(&a->head) + SLOTS - tail) % SLOTS;
        if (!ready && done)
            return a->failed ? -1 : 0;
        if (!ready && a->primed) {
            ++a->stalls;
            a->primed = false;
        }
        if (a->primed || ready >= PREROLL || done) {
            a->primed = true;
            int n = a->sizes[tail] - a->offset;
            if (n > limit)
                n = limit;
            memcpy(dst, a->chunks[tail] + a->offset, n);
            a->offset += n;
            if (a->offset == a->sizes[tail]) {
                a->offset = 0;
                atomic_store(&a->tail, (tail + 1) % SLOTS);
            }
            return n;
        }
        vTaskDelay(pdMS_TO_TICKS(4));
    }
    return -1;
}

void ahead_stop(Ahead *a) {
    atomic_store(&a->stop, true);
    while (!atomic_load(&a->done))
        vTaskDelay(pdMS_TO_TICKS(2));
}
