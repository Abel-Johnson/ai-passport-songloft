#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint8_t version, volume, timer, light, blank;
    int playlist, index;
} Prefs;

typedef enum { HOME, SETTINGS, LISTS, CONFIRM } Page;
typedef enum { CHOOSE, TIMER, LIGHT, BLANK, RESET, BACK, OPTIONS } Option;
typedef enum {
    LOADING,
    SETUP,
    READY,
    PLAYING,
    FINISHED,
    OFFLINE,
    SERVICE_UNREACHABLE,
    SETUP_FAILED,
    DENIED,
    EMPTY,
    BAD_DATA,
    BAD_AUDIO,
    STORAGE,
    SETUP_EXPIRED
} Status;
typedef enum { TRACK, BROWSE, STOP, RECONFIGURE } Operation;

typedef struct {
    int generation, playlist, index, seek;
    bool play;
    Operation op;
} Request;

typedef struct {
    int generation, id, total, seconds, duration, index;
    Status status;
    char name[112], artist[64], local_ip[16];
} Result;

typedef struct {
    Prefs prefs;
    Page page;
    Option option;
    Result item;
    int generation, list_index, seconds;
    bool playing, asleep, consumed, held;
    int64_t idle_since, deadline;
} Night;

extern const int minutes[], brightness[], timeout_s[];
Prefs defaults(void);
bool valid_prefs(Prefs p);
int step(int current, int count, int direction);
int backlight(const Night *n, int64_t now);
bool key_action(Night *n, int64_t now, bool press, bool release, bool hold);
int remaining(const Night *n, int64_t now);
int fade_gain(const Night *n, int64_t now);
Request request(Night *n, Operation op, int64_t now);
bool accept_result(Night *n, const Result *r);
size_t id3_skip(const unsigned char *header);
int downmix(int16_t *pcm, int samples, int channels, int gain);
bool valid_address(const char *s);
void utf8_copy(char *dest, size_t cap, const char *text);

#define SETUP_SSID "Moon-Songloft"
#define MAX_NETWORKS 32
typedef struct {
    char ssid[33];
    int rssi;
    bool open;
} NetworkChoice;

bool valid_ssid(const char *s);
size_t add_network(NetworkChoice *list, size_t count, const char *ssid, int rssi, bool open);
