#include "night.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    Night n = {.prefs = defaults()};
    assert(valid_prefs(n.prefs) && n.prefs.volume == 20);
    Prefs bad = defaults();
    bad.blank = 3;
    assert(!valid_prefs(bad));
    bad = defaults();
    bad.version = 0;
    assert(!valid_prefs(bad));
    assert(step(0, 5, -1) == 4 && step(4, 5, 1) == 0);
    assert(step(0, 0, 1) == 0 && step(0, 1, -1) == 0);
    assert(backlight(&n, 29999) == 35 && backlight(&n, 30000) == 8);
    assert(backlight(&n, 60000) == 0);
    n.asleep = true;
    assert(!key_action(&n, 61000, true, false, false));
    assert(!n.asleep && !key_action(&n, 61500, false, false, true));
    assert(!key_action(&n, 61600, false, true, false));
    assert(!key_action(&n, 62000, true, false, false));
    assert(key_action(&n, 62100, false, true, false));
    assert(!key_action(&n, 63000, true, false, false));
    assert(key_action(&n, 63500, false, false, true));
    assert(!key_action(&n, 63600, false, true, false));
    Request first = request(&n, TRACK, 0);
    assert(!first.play && remaining(&n, 0) == -1);
    n.playing = true;
    Request next = request(&n, TRACK, 1000);
    assert(next.play && remaining(&n, 1000) == 1800);
    assert(!accept_result(&n, &(Result){.generation = first.generation, .status = FINISHED}));
    assert(
        accept_result(&n, &(Result){.generation = next.generation, .status = PLAYING, .seconds = 12}));
    assert(n.seconds == 12);
    request(&n, TRACK, 61000);
    assert(remaining(&n, 61000) == 1740);
    assert(fade_gain(&n, 1786000) == 100 && fade_gain(&n, 1793500) == 50);
    assert(fade_gain(&n, 1801000) == 0 && remaining(&n, 1801000) == 0);
    request(&n, STOP, 1801000);
    assert(n.deadline == 0 && !n.playing);
    n.playing = true;
    n.prefs.timer = 0;
    request(&n, TRACK, 3500);
    assert(n.deadline == 0 && fade_gain(&n, 99999999) == 100);
    assert(accept_result(&n, &(Result){.generation = n.generation, .status = DENIED}));
    assert(!n.playing);
    int16_t pcm[] = {-32768, -32768, 32767, 32767, 3000, -3000};
    assert(downmix(pcm, 6, 2, 50) == 3);
    assert(pcm[0] == -16384 && pcm[1] == 16383 && pcm[2] == 0);
    assert(downmix(pcm, 3, 1, 0) == 3 && pcm[1] == 0);
    assert(downmix(pcm, 3, 0, 100) == 0);
    unsigned char tag[] = {'I', 'D', '3', 4, 0, 16, 0, 0, 2, 1};
    assert(id3_skip(tag) == 277);
    tag[8] = 128;
    assert(!id3_skip(tag));
    assert(valid_address("192.168.1.20:58091") && valid_address("10.0.0.1:80"));
    assert(valid_address("172.31.1.2:65535") && !valid_address("172.32.1.2:80"));
    assert(!valid_address("192.168.1.20:0") && !valid_address("10.0.0.5:65536"));
    assert(!valid_address("10.1.1.1:80/f") && !valid_address("192.168.1.1:80@example.org"));
    assert(!valid_address("010.0.0.1:80") && !valid_address("10.1.1.1:"));
    NetworkChoice list[MAX_NETWORKS] = {0};
    size_t count = add_network(list, 0, "睡前 Wi-Fi", -36, false);
    assert(count == 1);
    assert(add_network(list, count, "", -38, false) == 1);
    assert(add_network(list, count, SETUP_SSID, -42, false) == 1);
    assert(add_network(list, count, "睡前 Wi-Fi", -63, false) == 1);
    assert(list[0].rssi == -36 && !list[0].open);
    count = add_network(list, count, " A<&B> ", -78, true);
    assert(count == 2 && list[1].open && !strcmp(list[1].ssid, " A<&B> "));
    assert(add_network(list, MAX_NETWORKS, "extra", -91, true) == MAX_NETWORKS);
    assert(valid_ssid("12345678901234567890123456789012"));
    assert(!valid_ssid("123456789012345678901234567890123"));
    assert(!valid_ssid("bad\nname") && !valid_ssid("bad\xc0\x80"));
    assert(!valid_ssid("bad\xf0\x9f") && !valid_ssid("\xed\xa0\x80"));
    assert(valid_ssid("家里的 Wi-Fi 🌙"));
    assert(valid_address("192.168.255.254:65535"));
    assert(accept_result(&n, &(Result){.generation = n.generation,
                                       .status = SERVICE_UNREACHABLE,
                                       .local_ip = "192.168.1.52"}));
    assert(!strcmp(n.item.local_ip, "192.168.1.52") && !n.playing);
    char text[6];
    utf8_copy(text, sizeof text, "晚安");
    assert(!strcmp(text, "晚"));
    puts("Songloft playback, timer, buttons, audio and network checks: PASS");
}
