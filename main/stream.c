#include "player.h"
#include "ahead.h"
#include "bsp_audio.h"
#include "esp_log.h"
#include "mp3dec.h"
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Keep a full frame window plus one incoming chunk contiguous for Helix.
#define INPUT (2048 + CHUNK)
#define PCM_SAMPLES 2304

// Keep ID3 artwork out of the decoder and bound memory regardless of tag length.
static Status decode(Ahead *a, Request job, int *elapsed, HMP3Decoder decoder,
                     unsigned char *buf, int16_t *pcm) {
    int bytes = 0;
    while (bytes < 10) {
        int n = ahead_read(a, buf + bytes, 10 - bytes);
        if (n <= 0)
            return n < 0 ? OFFLINE : BAD_AUDIO;
        bytes += n;
    }
    size_t skip = id3_skip(buf);
    if (skip) {
        if (skip > 16 * 1024 * 1024)
            return BAD_AUDIO;
        skip -= 10;
        while (skip && !cancelled()) {
            int n = ahead_read(a, buf, skip > INPUT ? INPUT : (int)skip);
            if (n <= 0)
                return OFFLINE;
            skip -= n;
        }
        bytes = 0;
        a->primed = false; // Refill after skipping album art.
    }
    int hz = 0, volume = -1, errors = 0, last = -1;
    int64_t us = (int64_t)job.seek * 1000000;
    unsigned char *cursor = buf;
    bool eof = false;
    while (!cancelled()) {
        if (!eof && bytes < 2048) {
            memmove(buf, cursor, bytes);
            cursor = buf;
            int count = ahead_read(a, buf + bytes, INPUT - bytes);
            if (count < 0)
                return OFFLINE;
            eof = count == 0;
            bytes += count;
            if (count && bytes < 2048)
                continue;
        }
        if (bytes < 4)
            break;
        int sync = MP3FindSyncWord(cursor, bytes);
        if (sync < 0) {
            if (eof)
                break;
            cursor += bytes - 1;
            bytes = 1;
            if (++errors > 32)
                return BAD_AUDIO;
            continue;
        }
        bytes -= sync;
        cursor += sync;
        if (bytes < 2048 && !eof)
            continue;
        if (bytes < 4)
            break;
        int before = bytes;
        int err = MP3Decode(decoder, &cursor, &bytes, pcm, 0);
        if (err) {
            if (bytes >= before) {
                ++cursor;
                --bytes;
            }
            if (bytes < 0 || ++errors > 32)
                return BAD_AUDIO;
            continue;
        }
        errors = 0;
        MP3FrameInfo frame;
        MP3GetLastFrameInfo(decoder, &frame);
        if (frame.outputSamps <= 0 || frame.outputSamps > PCM_SAMPLES || frame.samprate < 8000 ||
            frame.samprate > 48000 || frame.bitsPerSample != 16)
            return BAD_AUDIO;
        if (cancelled())
            break;
        if (hz != frame.samprate) {
            hz = frame.samprate;
            if (bsp_audio_init() != ESP_OK || bsp_audio_wake() != ESP_OK ||
                bsp_audio_set_format(hz, 16, 1) != ESP_OK)
                return BAD_AUDIO;
            volume = -1;
        }
        int target = output_volume();
        if (target != volume)
            bsp_audio_set_volume(volume = target);
        int gain = volume ? output_gain() : 0;
        int count = downmix(pcm, frame.outputSamps, frame.nChans, gain);
        if (!count || bsp_audio_write(pcm, count * sizeof(*pcm)) != ESP_OK)
            return BAD_AUDIO;
        us += (int64_t)count * 1000000 / hz;
        *elapsed = (int)(us / 1000000);
        if (*elapsed != last) {
            last = *elapsed;
            report(&(Result){.generation = job.generation, .status = PLAYING, .seconds = last});
        }
    }
    return hz ? FINISHED : BAD_AUDIO;
}

Status stream(esp_http_client_handle_t http, Request job, int *elapsed) {
    Ahead *a = malloc(sizeof(*a));
    unsigned char *input = malloc(INPUT);
    int16_t *pcm = malloc(PCM_SAMPLES * sizeof(*pcm));
    HMP3Decoder decoder = MP3InitDecoder();
    Status result = BAD_AUDIO;
    if (a && input && pcm && decoder && esp_http_client_set_timeout_ms(http, 250) == ESP_OK) {
        ahead_init(a, http);
        if (xTaskCreate(ahead_fetch, "mp3_fetch", 4096, a, 5, NULL) == pdPASS) {
            result = decode(a, job, elapsed, decoder, input, pcm);
            ahead_stop(a);
            ESP_LOGI("moon", "stream refills after empty queue: %d", a->stalls);
        }
    }
    free(a);
    if (decoder)
        MP3FreeDecoder(decoder);
    free(input);
    free(pcm);
    if (bsp_audio_sleep() != ESP_OK)
        result = BAD_AUDIO;
    ESP_LOGI("moon", "minimum free heap %lu", (unsigned long)esp_get_minimum_free_heap_size());
    return result;
}
