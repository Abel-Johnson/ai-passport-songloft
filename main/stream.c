#include "player.h"
#include "bsp_audio.h"
#include "esp_log.h"
#include "mp3dec.h"
#include <stdlib.h>
#include <string.h>

#define INPUT 12288
#define PCM_SAMPLES 2304

// Keep ID3 artwork out of the decoder and bound memory regardless of tag length.
static int read_block(esp_http_client_handle_t http, unsigned char *dst, int len) {
    int n = esp_http_client_read(http, (char *)dst, len);
    if (!n && !esp_http_client_is_complete_data_received(http))
        return -1;
    return n;
}

static Status decode(esp_http_client_handle_t http, Request job, int *elapsed, HMP3Decoder decoder,
                     unsigned char *buf, int16_t *pcm) {
    int bytes = read_block(http, buf, 10);
    if (bytes != 10)
        return bytes < 0 ? OFFLINE : BAD_AUDIO;
    size_t skip = id3_skip(buf);
    if (skip) {
        if (skip > 16 * 1024 * 1024)
            return BAD_AUDIO;
        skip -= 10;
        while (skip && !cancelled()) {
            int n = read_block(http, buf, skip > INPUT ? INPUT : (int)skip);
            if (n <= 0)
                return OFFLINE;
            skip -= n;
        }
        bytes = 0;
    }
    int hz = 0, volume = -1, errors = 0, last = -1;
    int64_t us = (int64_t)job.seek * 1000000;
    unsigned char *cursor = buf;
    bool eof = false;
    while (!cancelled()) {
        if (!eof && bytes < 2048) {
            memmove(buf, cursor, bytes);
            cursor = buf;
            int count = read_block(http, buf + bytes, INPUT - bytes);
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
    unsigned char *input = malloc(INPUT);
    int16_t *pcm = malloc(PCM_SAMPLES * sizeof(*pcm));
    HMP3Decoder decoder = MP3InitDecoder();
    Status result = BAD_AUDIO;
    if (input && pcm && decoder)
        result = decode(http, job, elapsed, decoder, input, pcm);
    if (decoder)
        MP3FreeDecoder(decoder);
    free(input);
    free(pcm);
    if (bsp_audio_sleep() != ESP_OK)
        result = BAD_AUDIO;
    ESP_LOGI("moon", "minimum free heap %lu", (unsigned long)esp_get_minimum_free_heap_size());
    return result;
}
