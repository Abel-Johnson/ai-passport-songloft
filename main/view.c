#include "player.h"
#include "bsp_display.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(night_font);
enum {
    SKY = 0x10182F,
    CARD = 0x1E3052,
    GOLD = 0xFFDA93,
    MILK = 0xFAF5EC,
    MIST = 0xADC1E4,
    MINT = 0x94E2D0,
    INDIGO = 0x314873
};

static lv_obj_t *root, *art, *rail, *fill, *highlight, *labels[11];

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int radius, int color) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    return obj;
}

static void init_scene(void) {
    root = lv_screen_active();
    lv_obj_remove_style_all(root);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root, lv_color_hex(SKY), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    art = box(root, 14, 39, 212, 85, 20, CARD);
    // Crescent behind two banks of clouds.
    box(art, 78, 12, 55, 55, 28, GOLD);
    box(art, 95, 5, 46, 46, 23, CARD);
    for (int i = 0; i < 4; ++i) {
        int x = (int[]){31, 58, 152, 179}[i];
        int y = (int[]){34, 17, 39, 20}[i];
        box(art, x - 4, y - 1, 10, 2, 1, i % 2 ? MINT : GOLD);
        box(art, x, y - 5, 2, 10, 1, i % 2 ? MINT : GOLD);
    }
    box(art, 22, 65, 68, 7, 4, INDIGO);
    box(art, 36, 55, 20, 17, 9, INDIGO);
    box(art, 51, 48, 28, 24, 12, INDIGO);
    box(art, 117, 63, 60, 6, 3, MIST);
    box(art, 126, 50, 24, 19, 10, MIST);
    box(art, 145, 56, 18, 13, 7, MIST);
    rail = box(root, 20, 189, 200, 4, 2, INDIGO);
    fill = box(rail, 0, 0, 1, 4, 2, MINT);
    highlight = box(root, 14, 260, 212, 32, 12, CARD);
    for (size_t i = 0; i < 11; ++i) {
        labels[i] = lv_label_create(root);
        lv_obj_remove_style_all(labels[i]);
        lv_obj_set_style_text_font(labels[i], &night_font, 0);
        lv_obj_set_style_text_align(labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(labels[i], LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text(labels[i], "");
    }
}

static void show(lv_obj_t *o, bool visible) {
    if (visible)
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void line(int slot, int y, int color, const char *s) {
    lv_obj_t *o = labels[slot];
    int x = slot == 0 ? 17 : slot == 1 ? 162 : 14;
    int width = slot == 0 ? 136 : slot == 1 ? 60 : 212;
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, width, 21);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    if (strcmp(lv_label_get_text(o), s))
        lv_label_set_text(o, s);
    show(o, true);
}

// Only display supported code points. An explicit '?' denotes unsupported text.
static void metadata(int slot, int y, int color, const char *s) {
    char clean[116];
    size_t len = 0;
    while (*s && len < sizeof(clean) - 4) {
        const unsigned char c = *s;
        int bytes = c < 128                  ? 1
                    : c >= 0xc2 && c <= 0xdf ? 2
                    : c >= 0xe0 && c <= 0xef ? 3
                    : c >= 0xf0 && c <= 0xf4 ? 4
                                             : 0;
        unsigned cp = bytes == 1 ? c : c & (0x7f >> bytes);
        for (int i = 1; i < bytes; ++i) {
            if ((s[i] & 0xc0) != 0x80) {
                bytes = 0;
                break;
            }
            cp = cp * 64 + (s[i] & 63);
        }
        lv_font_glyph_dsc_t glyph = {0};
        if (bytes && cp >= 32 && (bytes < 3 || cp >= 2048) && (bytes < 4 || cp >= 65536) &&
            lv_font_get_glyph_dsc(&night_font, &glyph, cp, 0) && !glyph.is_placeholder) {
            memcpy(clean + len, s, bytes);
            len += bytes;
        } else
            clean[len++] = '?';
        s += bytes ? bytes : 1;
    }
    clean[len] = 0;
    line(slot, y, color, clean);
}

static void settings(const Night *n) {
    char timer[48], light[40], blank[40];
    const Prefs *p = &n->prefs;
    if (p->timer)
        snprintf(timer, sizeof timer, "定时停止   %d 分钟", minutes[p->timer]);
    else
        strcpy(timer, "定时停止   关闭");
    snprintf(light, sizeof light, "屏幕亮度   %d%%", brightness[p->light]);
    snprintf(blank, sizeof blank, "自动熄屏   %d 分钟", timeout_s[p->blank] / 60);
    const char *rows[] = {"选择歌单", timer, light, blank, "重新配网与登录", "返回播放页"};
    show(highlight, true);
    lv_obj_set_y(highlight, 43 + 39 * n->option);
    for (int i = 0; i < OPTIONS; ++i)
        line(i + 2, 49 + 39 * i, (int)n->option == i ? GOLD : MILK, rows[i]);
    line(8, 288, MIST, "上下选择   确认修改");
}

static const char *message(Status status) {
    switch (status) {
    case OFFLINE:
        return "Wi-Fi 未连接";
    case SERVICE_UNREACHABLE:
        return "无法连接 Songloft";
    case SETUP_FAILED:
        return "配网热点启动失败";
    case DENIED:
        return "登录失败或令牌失效";
    case EMPTY:
        return "这里还没有歌曲";
    case BAD_DATA:
        return "曲库响应异常";
    case BAD_AUDIO:
        return "音频无法播放";
    case STORAGE:
        return "设备初始化或存储异常";
    case SETUP_EXPIRED:
        return "配网已超时";
    default:
        return "正在连接 Songloft";
    }
}

static void content(const Night *n, int64_t now) {
    char buf[80];
    const Result *r = &n->item;
    const Prefs *p = &n->prefs;
    if (n->page == SETTINGS) {
        settings(n);
        return;
    }
    show(art, true);
    if (n->page == CONFIRM) {
        line(2, 149, GOLD, "清除本机网络和登录？");
        line(3, 184, MILK, "不会删除曲库歌曲");
        line(4, 244, MINT, "长按确认继续");
        line(5, 278, MIST, "短按任意键取消");
    } else if (r->status == SETUP) {
        line(2, 134, MILK, "手机连接以下热点");
        line(3, 159, GOLD, SETUP_SSID);
        snprintf(buf, sizeof buf, "密码  %.12s", r->name);
        line(4, 186, MINT, buf);
        line(5, 220, MILK, "浏览器打开");
        line(6, 245, GOLD, "http://192.168.4.1");
        line(7, 282, MIST, "热点开放五分钟");
    } else if (r->status == LOADING || r->status >= OFFLINE) {
        line(2, 154, GOLD, message(r->status));
        if (r->status == SERVICE_UNREACHABLE) {
            snprintf(buf, sizeof buf, "本机 IP  %.15s", r->local_ip);
            line(6, 182, MILK, buf);
        } else if (r->status == OFFLINE) {
            line(6, 182, MILK, "检查信号和密码");
        }
        if (r->status != LOADING) {
            line(3, 210, MINT, "短按确认重试");
            line(4, 249, MILK, "长按确认打开设置");
            line(5, 277, MIST,
                 r->status == SERVICE_UNREACHABLE ? "检查网段和服务地址"
                 : r->status == OFFLINE           ? "请选择 2.4 GHz 网络"
                                                  : "可更换歌单或重新登录");
        }
    } else if (n->page == LISTS) {
        metadata(2, 151, GOLD, r->name);
        snprintf(buf, sizeof buf, "%d / %d", n->list_index + 1, r->total);
        line(3, 184, MIST, buf);
        line(4, 241, MINT, "上下浏览   确认选择");
        line(5, 277, MIST, "长按确认返回");
    } else {
        metadata(2, 132, MILK, r->name);
        snprintf(buf, sizeof buf, "第 %d 首 / 共 %d 首", p->index + 1, r->total);
        metadata(3, 157, MIST, r->artist[0] ? r->artist : buf);
        show(rail, true);
        int w = r->duration > 0 ? (int)(200LL * n->seconds / r->duration) : 0;
        show(fill, w > 0);
        lv_obj_set_width(fill, w > 200 ? 200 : w);
        snprintf(buf, sizeof buf, "%02d:%02d     %s     音量 %d", n->seconds / 60, n->seconds % 60,
                 n->playing ? (r->status == PLAYING ? "播放中" : "缓冲中") : "待播放", p->volume);
        line(4, 201, MINT, buf);
        int left = remaining(n, now);
        if (left > 0)
            snprintf(buf, sizeof buf, "%02d:%02d 后停止", left / 60, left % 60);
        else if (p->timer)
            snprintf(buf, sizeof buf, "定时 %d 分钟", minutes[p->timer]);
        else
            strcpy(buf, "定时已关闭");
        line(5, 226, GOLD, buf);
        show(highlight, true);
        lv_obj_set_y(highlight, 253);
        line(6, 259, MILK, n->playing ? "上首     确认暂停     下首" : "上首     确认播放     下首");
        line(7, 290, MIST, "长按上下音量  确认设置");
    }
}

void draw(const Night *n, int battery, int64_t now) {
    if (!bsp_lvgl_lock(100))
        return;
    if (!root)
        init_scene();
    show(art, false);
    show(rail, false);
    show(highlight, false);
    for (int i = 2; i < 11; ++i)
        show(labels[i], false);
    line(0, 11, GOLD, n->page == SETTINGS ? "睡前设置" : n->page == LISTS ? "选歌单" : "Songloft 播放器");
    char soc[16] = "--";
    if (battery >= 0 && battery <= 100)
        snprintf(soc, sizeof soc, "%d%%", battery);
    line(1, 11, MIST, soc);
    content(n, now);
    bsp_lvgl_unlock();
}
