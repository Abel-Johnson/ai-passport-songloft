#include "night.h"
#include <string.h>

const int minutes[] = {0, 15, 30, 45, 60};
const int brightness[] = {15, 35, 60, 80};
const int timeout_s[] = {60, 120, 300};

Prefs defaults(void) {
    return (Prefs){.version = 1, .volume = 20, .timer = 2, .light = 1, .blank = 0};
}

bool valid_prefs(Prefs p) {
    return p.version == 1 && p.volume <= 60 && p.volume % 5 == 0 && p.timer < 5 && p.light < 4 &&
           p.blank < 3 && p.playlist >= 0 && p.index >= 0 && p.index < 10000000;
}

int step(int current, int count, int direction) {
    if (count <= 0)
        return 0;
    if (direction < 0)
        return current <= 0 ? count - 1 : current - 1;
    return current >= count - 1 ? 0 : current + 1;
}

int backlight(const Night *n, int64_t now) {
    int64_t idle = now - n->idle_since;
    if (idle >= 1000 * timeout_s[n->prefs.blank])
        return 0;
    return idle >= 30000 ? 8 : brightness[n->prefs.light];
}

// Derive short actions from release. Late click/double-click events are ignored.
bool key_action(Night *n, int64_t now, bool press, bool release, bool hold) {
    if (press) {
        n->consumed = n->asleep;
        n->held = true;
        n->asleep = false;
        n->idle_since = now;
        return false;
    }
    if (!n->held || (!release && !hold))
        return false;
    n->idle_since = now;
    n->held = false;
    return !n->consumed;
}

int remaining(const Night *n, int64_t now) {
    if (!n->deadline)
        return -1;
    return now >= n->deadline ? 0 : (int)((n->deadline - now + 999) / 1000);
}

int fade_gain(const Night *n, int64_t now) {
    if (!n->deadline || n->deadline - now >= 15000)
        return 100;
    return now >= n->deadline ? 0 : (int)((n->deadline - now) / 150);
}

Request request(Night *n, Operation op, int64_t now) {
    if (op != TRACK)
        n->playing = false;
    if (!n->playing)
        n->deadline = 0;
    else if (!n->deadline && n->prefs.timer)
        n->deadline = now + minutes[n->prefs.timer] * 60000;
    if (op != STOP)
        n->item = (Result){.status = LOADING};
    else
        n->item.status = n->item.id ? READY : LOADING;
    return (Request){.op = op,
                     .generation = ++n->generation,
                     .playlist = n->prefs.playlist,
                     .index = op == BROWSE ? n->list_index : n->prefs.index,
                     .play = n->playing,
                     .seek = n->seconds};
}

bool accept_result(Night *n, const Result *r) {
    if (r->generation != n->generation)
        return false;
    if (r->status == PLAYING || r->status == FINISHED) {
        n->seconds = r->seconds;
        n->item.status = r->status;
    } else {
        n->item = *r;
        if (r->status == READY && n->page != LISTS)
            n->prefs.index = r->index;
        if (r->status >= OFFLINE) {
            n->playing = false;
            n->deadline = 0;
        }
    }
    return true;
}

size_t id3_skip(const unsigned char *h) {
    if (memcmp(h, "ID3", 3) || (h[6] | h[7] | h[8] | h[9]) & 128)
        return 0;
    return 10 + (h[6] << 21) + (h[7] << 14) + (h[8] << 7) + h[9] +
           ((h[3] == 4 && (h[5] & 16)) ? 10 : 0);
}

int downmix(int16_t *pcm, int samples, int channels, int gain) {
    if (channels != 1 && channels != 2)
        return 0;
    int count = samples / channels;
    for (int i = 0; i < count; ++i) {
        int sample = channels == 1 ? pcm[i] : (pcm[2 * i] + pcm[2 * i + 1]) / 2;
        pcm[i] = (int16_t)(sample * gain / 100);
    }
    return count;
}

// Only an RFC1918 IPv4 endpoint and an explicit TCP port are accepted.
bool valid_address(const char *s) {
    unsigned parts[5] = {0};
    for (int i = 0; i < 5; ++i) {
        const char *start = s;
        while (*s >= '0' && *s <= '9') {
            parts[i] = parts[i] * 10 + (*s++ - '0');
            if (parts[i] > (i == 4 ? 65535U : 255U))
                return false;
        }
        if (s == start || (s > start + 1 && *start == '0'))
            return false;
        if (*s++ != (i == 4 ? 0 : i == 3 ? ':' : '.'))
            return false;
    }
    return parts[4] && (parts[0] == 10 || (parts[0] == 192 && parts[1] == 168) ||
                        (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31));
}

void utf8_copy(char *dest, size_t cap, const char *text) {
    if (!cap)
        return;
    size_t len = strlen(text);
    if (len >= cap) {
        len = cap - 1;
        while (len && (text[len] & 0xc0) == 0x80)
            --len;
    }
    memcpy(dest, text, len);
    dest[len] = 0;
}

// SSIDs are octets. Only names that can round-trip through the UTF-8 setup page
// are offered. Keep leading/trailing spaces and case exactly as advertised.
bool valid_ssid(const char *s) {
    size_t size = strlen(s);
    if (size == 0 || size > 32)
        return false;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = *p++;
        if (c < 0x20 || c == 0x7f)
            return false;
        if (c < 0x80)
            continue;
        if (c < 0xc2 || c > 0xf4)
            return false;
        if ((c == 0xe0 && *p < 0xa0) || (c == 0xed && *p >= 0xa0) || (c == 0xf0 && *p < 0x90) ||
            (c == 0xf4 && *p >= 0x90))
            return false;
        for (int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3; n > 0; --n)
            if ((*p++ & 0xc0) != 0x80)
                return false;
    }
    return true;
}

// ESP-IDF gives us strongest first, so the first occurrence wins.
size_t add_network(NetworkChoice *list, size_t count, const char *ssid, int rssi, bool open) {
    if (count >= MAX_NETWORKS || !valid_ssid(ssid) || !strcmp(ssid, SETUP_SSID))
        return count;
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(list[i].ssid, ssid))
            return count;
    NetworkChoice *dest = &list[count];
    strcpy(dest->ssid, ssid);
    dest->rssi = rssi;
    dest->open = open;
    return count + 1;
}
