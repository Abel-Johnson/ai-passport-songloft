#include "player.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nvs_flash.h"
#include <stdatomic.h>
#include <string.h>

typedef struct {
    bsp_btn_t key;
    bsp_btn_ev_t event;
} Key;
static QueueHandle_t jobs, replies, keys;
static atomic_int volume, gain;
static Night night;

bool cancelled(void) {
    return uxQueueMessagesWaiting(jobs) != 0;
}
int output_volume(void) {
    return atomic_load(&volume);
}
int output_gain(void) {
    return atomic_load(&gain);
}
Request next_request(void) {
    Request job;
    xQueueReceive(jobs, &job, portMAX_DELAY);
    return job;
}

void report(const Result *r) {
    xQueueSend(replies, r, portMAX_DELAY);
}

static void on_button(bsp_btn_t key, bsp_btn_ev_t event, void *unused) {
    if (event == BSP_BTN_PRESS || event == BSP_BTN_RELEASE || event == BSP_BTN_LONG) {
        Key k = {key, event};
        xQueueSend(keys, &k, 0);
    }
}

static void submit(Operation op, int64_t now) {
    // If playback was interrupted during lookup, reload the selection silently.
    if (op == STOP && !night.item.id) {
        night.playing = false;
        op = TRACK;
    }
    Request job = request(&night, op, now);
    xQueueOverwrite(jobs, &job);
}

static void move_song(int dir, int64_t now) {
    Night *n = &night;
    if (n->item.total > 0)
        n->prefs.index = step(n->prefs.index, n->item.total, dir);
    else if (dir > 0)
        ++n->prefs.index;
    else if (n->prefs.index > 0)
        --n->prefs.index;
    n->seconds = 0;
    submit(TRACK, now);
}

static void action(bsp_btn_t key, bool held, int64_t now) {
    Night *n = &night;
    Prefs *p = &n->prefs;
    bool ok = key == BSP_BTN_OK;
    int dir = key == BSP_BTN_UP ? -1 : 1;
    if (n->item.status == SETUP || (n->item.status == LOADING && !n->playing))
        return;
    if (n->page == CONFIRM) {
        if (ok && held) {
            n->page = HOME;
            n->seconds = p->playlist = p->index = 0;
            submit(RECONFIGURE, now);
        } else
            n->page = SETTINGS;
        return;
    }
    if (held && ok) {
        if (n->page == LISTS) {
            n->page = HOME;
            submit(TRACK, now);
        } else {
            n->page = n->page == HOME ? SETTINGS : HOME;
            n->option = CHOOSE;
        }
        return;
    }
    if (n->page == SETTINGS) {
        if (!ok) {
            n->option = step(n->option, OPTIONS, dir);
            return;
        }
        switch (n->option) {
        case CHOOSE:
            n->page = LISTS;
            n->list_index = 0;
            submit(BROWSE, now);
            break;
        case TIMER:
            p->timer = (p->timer + 1) % 5;
            n->deadline = n->playing && p->timer ? now + minutes[p->timer] * 60000 : 0;
            break;
        case LIGHT:
            p->light = (p->light + 1) % 4;
            break;
        case BLANK:
            p->blank = (p->blank + 1) % 3;
            break;
        case RESET:
            n->page = CONFIRM;
            break;
        default:
            n->page = HOME;
            break;
        }
        return;
    }
    if (n->page == LISTS) {
        if (!ok && n->item.total) {
            n->list_index = step(n->list_index, n->item.total, dir);
            submit(BROWSE, now);
        } else if (ok && n->item.status == READY) {
            p->playlist = n->item.id;
            p->index = n->seconds = 0;
            n->page = HOME;
            submit(TRACK, now);
        } else if (ok)
            submit(BROWSE, now);
        return;
    }
    if (held) {
        if (dir < 0 && p->volume < 60)
            p->volume += 5;
        if (dir > 0 && p->volume >= 5)
            p->volume -= 5;
    } else if (ok) {
        if (n->item.status == SETUP_EXPIRED) {
            submit(RECONFIGURE, now);
        } else if (n->playing) {
            submit(STOP, now);
        } else {
            n->playing = n->item.status == READY && n->item.id > 0;
            submit(TRACK, now);
        }
    } else if (n->item.status != LOADING)
        move_song(dir, now);
}

static bool save_prefs(Prefs p) {
    nvs_handle_t h;
    if (nvs_open("moon", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool success = nvs_set_blob(h, "prefs", &p, sizeof p) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return success;
}

void app_main(void) {
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init())
        return;
    bsp_display_backlight(35);
    bool battery_ok = bsp_i2c_init() == ESP_OK && bsp_battery_init() == ESP_OK;
    night.prefs = defaults();
    nvs_handle_t h;
    bool storage = nvs_flash_init() == ESP_OK;
    if (storage && nvs_open("moon", NVS_READONLY, &h) == ESP_OK) {
        size_t size = sizeof(Prefs);
        if (nvs_get_blob(h, "prefs", &night.prefs, &size) != ESP_OK || size != sizeof(Prefs) ||
            !valid_prefs(night.prefs))
            night.prefs = defaults();
        nvs_close(h);
    }
    Prefs saved = night.prefs, seen = saved;
    jobs = xQueueCreate(1, sizeof(Request));
    replies = xQueueCreate(6, sizeof(Result));
    keys = xQueueCreate(12, sizeof(Key));
    if (!storage || !jobs || !replies || !keys || bsp_button_init(on_button, NULL) != ESP_OK ||
        xTaskCreate(network_worker, "songloft", 10240, NULL, 6, NULL) != pdPASS) {
        night.item.status = STORAGE;
        draw(&night, -1, 0);
        return;
    }
    int64_t now = esp_timer_get_time() / 1000;
    night.idle_since = now;
    submit(TRACK, now);
    int last_light = -1, battery = -1;
    int64_t next_battery = 0, render_at = 0, save_at = 0;
    for (;;) {
        Key k;
        bool key = xQueueReceive(keys, &k, pdMS_TO_TICKS(40)) == pdTRUE;
        now = esp_timer_get_time() / 1000;
        bool dirty = key;
        if (remaining(&night, now) == 0) {
            submit(STOP, now);
            dirty = true;
        }
        Result r;
        while (xQueueReceive(replies, &r, 0)) {
            if (!accept_result(&night, &r))
                continue;
            dirty = true;
            if (r.status == FINISHED)
                move_song(1, now);
            if (r.status == SETUP) {
                night.page = HOME;
                night.idle_since = now;
            }
        }
        if (key && key_action(&night, now, k.event == BSP_BTN_PRESS, k.event == BSP_BTN_RELEASE,
                              k.event == BSP_BTN_LONG))
            action(k.key, k.event == BSP_BTN_LONG, now);
        atomic_store(&volume, night.prefs.volume);
        atomic_store(&gain, fade_gain(&night, now));
        int light = backlight(&night, now);
        night.asleep = !light;
        if (light != last_light) {
            bsp_display_backlight(light);
            last_light = light;
            dirty = true;
        }
        if (memcmp(&seen, &night.prefs, sizeof seen)) {
            seen = night.prefs;
            save_at = now + 1800;
        }
        if (now >= save_at && memcmp(&saved, &seen, sizeof seen)) {
            if (save_prefs(seen))
                saved = seen;
            else
                ESP_LOGW("moon", "settings save failed");
            save_at = now + 30000;
        }
        if (light && now >= next_battery) {
            if (battery_ok)
                battery = bsp_battery_soc();
            next_battery = now + 60000;
            dirty = true;
        }
        if (light && (dirty || now >= render_at)) {
            draw(&night, battery, now);
            render_at = now + 1000;
        }
    }
}
