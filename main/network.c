#include "player.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include <stdlib.h>
#include "esp_log.h"
#include "freertos/event_groups.h"
#include "nvs.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

#define ONLINE BIT0
#define SUBMITTED BIT1
#define MAX_JSON 12288

typedef struct {
    uint8_t version;
    char ssid[33], wifi[64], host[22], token[1024], refresh[1024];
} Connection;
static Connection cfg;
static char user[96], password[160];
static EventGroupHandle_t signals;
static bool running;
static nvs_handle_t store;
extern const char setup_page[] asm("_binary_setup_html_start");

static const char *field(const cJSON *json, const char *key) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, key));
    return s ? s : "";
}

static bool copy(char *out, size_t cap, const char *s) {
    size_t len = strlen(s);
    if (len >= cap)
        return false;
    memcpy(out, s, len + 1);
    return true;
}

static bool valid_token(const char *token) {
    for (; *token; ++token)
        if (*token <= 32 || *token >= 127)
            return false;
    return true;
}

static bool valid_config(void) {
    return cfg.version == 1 && !cfg.ssid[32] && valid_ssid(cfg.ssid) && !cfg.wifi[63] &&
           (!cfg.wifi[0] || strlen(cfg.wifi) >= 8) && !cfg.host[21] && valid_address(cfg.host) &&
           !cfg.token[1023] && !cfg.refresh[1023] && valid_token(cfg.token);
}

static bool save_config(void) {
    return nvs_set_blob(store, "login", &cfg, sizeof cfg) == ESP_OK && nvs_commit(store) == ESP_OK;
}

static esp_err_t form(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_sendstr(req, setup_page);
}

// Only registered on the temporary WPA2 setup AP. HTTPD serializes handlers,
// so no scan can overlap a credential submission or the subsequent STA join.
static esp_err_t scan_networks(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (xEventGroupGetBits(signals) & SUBMITTED)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Setup complete");

    wifi_scan_config_t scan = {.scan_type = WIFI_SCAN_TYPE_ACTIVE,
                               .scan_time.active = {.min = 30, .max = 90},
                               .home_chan_dwell_time = 50};
    NetworkChoice *choices = calloc(MAX_NETWORKS, sizeof(*choices));
    wifi_ap_record_t *aps = calloc(MAX_NETWORKS, sizeof(*aps));
    uint16_t found = MAX_NETWORKS;
    size_t used = 0;
    cJSON *items = NULL;
    char *body = NULL;
    if (!choices || !aps)
        goto done;
    if (esp_wifi_scan_start(&scan, true) != ESP_OK) {
        esp_wifi_scan_stop();
        esp_wifi_clear_ap_list();
        goto done;
    }
    if (esp_wifi_scan_get_ap_records(&found, aps) != ESP_OK) {
        esp_wifi_clear_ap_list();
        goto done;
    }
    for (int i = 0; i < found; ++i) {
        aps[i].ssid[32] = 0;
        used = add_network(choices, used, (char *)aps[i].ssid, aps[i].rssi,
                           aps[i].authmode == WIFI_AUTH_OPEN);
    }
    free(aps);
    aps = NULL;
    items = cJSON_CreateArray();
    if (!items)
        goto done;
    for (size_t i = 0; i < used; ++i) {
        cJSON *item = cJSON_CreateObject();
        if (!item || !cJSON_AddItemToArray(items, item)) {
            cJSON_Delete(item);
            goto done;
        }
        if (!cJSON_AddStringToObject(item, "ssid", choices[i].ssid) ||
            !cJSON_AddNumberToObject(item, "rssi", choices[i].rssi) ||
            !cJSON_AddBoolToObject(item, "open", choices[i].open))
            goto done;
    }
    body = cJSON_PrintUnformatted(items);
done:
    free(aps);
    free(choices);
    cJSON_Delete(items);
    if (!body)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Scan failed");
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    esp_err_t sent = httpd_resp_sendstr(req, body);
    cJSON_free(body);
    return sent;
}

static esp_err_t configure(httpd_req_t *req) {
    char type[48];
    if (req->content_len == 0 || req->content_len > 2048 ||
        httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof type) != ESP_OK ||
        strcmp(type, "application/json") || (xEventGroupGetBits(signals) & SUBMITTED))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
    char *body = calloc(1, req->content_len + 1);
    if (!body)
        return ESP_FAIL;
    size_t used = 0;
    while (used < req->content_len) {
        int n = httpd_req_recv(req, body + used, req->content_len - used);
        if (n <= 0) {
            free(body);
            return ESP_FAIL;
        }
        used += n;
    }
    cJSON *root = cJSON_Parse(body);
    free(body);
    cfg = (Connection){.version = 1};
    bool valid = root && copy(cfg.ssid, sizeof cfg.ssid, field(root, "ssid")) &&
                 copy(cfg.wifi, sizeof cfg.wifi, field(root, "wifi")) &&
                 copy(cfg.host, sizeof cfg.host, field(root, "host")) &&
                 copy(cfg.token, sizeof cfg.token, field(root, "token")) &&
                 copy(user, sizeof user, field(root, "user")) &&
                 copy(password, sizeof password, field(root, "password")) && valid_config() &&
                 (cfg.token[0] || (user[0] && password[0]));
    cJSON_Delete(root);
    if (!valid)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid fields");
    esp_err_t err = httpd_resp_sendstr(req, "OK");
    if (err == ESP_OK)
        xEventGroupSetBits(signals, SUBMITTED);
    return err;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        xEventGroupSetBits(signals, ONLINE);
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
        xEventGroupClearBits(signals, ONLINE);
}

static esp_netif_t *station;

static bool boot_network(void) {
    signals = xEventGroupCreate();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    return signals && nvs_open("moon", NVS_READWRITE, &store) == ESP_OK && esp_netif_init() == ESP_OK &&
           esp_event_loop_create_default() == ESP_OK &&
           (station = esp_netif_create_default_wifi_sta()) && esp_netif_create_default_wifi_ap() &&
           esp_wifi_init(&init) == ESP_OK && esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK &&
           esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_event, NULL) ==
               ESP_OK &&
           esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL) == ESP_OK;
}

static Status provision(Request job) {
    if (running && esp_wifi_stop() != ESP_OK)
        return SETUP_FAILED;
    running = false;
    xEventGroupClearBits(signals, ONLINE | SUBMITTED);
    memset(&cfg, 0, sizeof cfg);
    memset(password, 0, sizeof password);
    memset(user, 0, sizeof user);
    esp_err_t erase = nvs_erase_key(store, "login");
    if ((erase != ESP_OK && erase != ESP_ERR_NVS_NOT_FOUND) || nvs_commit(store) != ESP_OK)
        return STORAGE;
    wifi_config_t ap = {
        .ap = {.ssid = SETUP_SSID, .max_connection = 1, .authmode = WIFI_AUTH_WPA2_PSK, .channel = 6}};
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK)
        return SETUP_FAILED;
    Result setup = {.generation = job.generation, .status = SETUP};
    snprintf(setup.name, sizeof setup.name, "%08lX%04lX", (unsigned long)esp_random(),
             (unsigned long)(esp_random() & 0xffff));
    strcpy((char *)ap.ap.password, setup.name);
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK || esp_wifi_start() != ESP_OK)
        return SETUP_FAILED;
    httpd_config_t conf = HTTPD_DEFAULT_CONFIG();
    conf.stack_size = 5120;
    conf.max_open_sockets = 3;
    conf.lru_purge_enable = true;
    httpd_handle_t server = NULL;
    httpd_uri_t get = {.uri = "/", .method = HTTP_GET, .handler = form};
    httpd_uri_t scan = {.uri = "/networks", .method = HTTP_GET, .handler = scan_networks};
    httpd_uri_t post = {.uri = "/setup", .method = HTTP_POST, .handler = configure};
    Status status = SETUP_FAILED;
    if (httpd_start(&server, &conf) == ESP_OK && httpd_register_uri_handler(server, &get) == ESP_OK &&
        httpd_register_uri_handler(server, &scan) == ESP_OK &&
        httpd_register_uri_handler(server, &post) == ESP_OK) {
        report(&setup);
        EventBits_t bits =
            xEventGroupWaitBits(signals, SUBMITTED, pdFALSE, pdTRUE, pdMS_TO_TICKS(300000));
        status = bits & SUBMITTED ? READY : SETUP_EXPIRED;
        if (status == READY)
            vTaskDelay(pdMS_TO_TICKS(650));
    }
    if (server)
        httpd_stop(server);
    esp_wifi_stop();
    if (status != READY)
        memset(&cfg, 0, sizeof cfg);
    report(&(Result){.generation = job.generation, .status = LOADING});
    return status;
}

static bool connect_station(void) {
    if (xEventGroupGetBits(signals) & ONLINE)
        return true;
    if (!running) {
        wifi_config_t sta = {0};
        memcpy(sta.sta.ssid, cfg.ssid, strlen(cfg.ssid));
        memcpy(sta.sta.password, cfg.wifi, strlen(cfg.wifi));
        if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
            esp_wifi_set_config(WIFI_IF_STA, &sta) != ESP_OK || esp_wifi_start() != ESP_OK)
            return false;
        running = true;
    }
    for (int i = 0; i < 3 && !cancelled(); ++i) {
        esp_wifi_connect();
        for (int t = 0; t < 50 && !cancelled(); ++t)
            if (xEventGroupWaitBits(signals, ONLINE, pdFALSE, pdTRUE, pdMS_TO_TICKS(100)) & ONLINE)
                return true;
    }
    return false;
}

// No redirects: never forward Bearer credentials to another origin.
static Status open_http(const char *path, const char *post, esp_http_client_handle_t *out) {
    char url[224], auth[sizeof cfg.token + 8];
    snprintf(url, sizeof url, "http://%s/api/v1/%s", cfg.host, path);
    esp_http_client_config_t config = {.url = url,
                                       .timeout_ms = 6000,
                                       .buffer_size = 2048,
                                       .buffer_size_tx = 1536,
                                       .disable_auto_redirect = true,
                                       .user_agent = "AI-Passport-Songloft/1.0",
                                       .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET};
    esp_http_client_handle_t h = esp_http_client_init(&config);
    *out = h;
    if (!h)
        return OFFLINE;
    if (post) {
        if (esp_http_client_set_header(h, "Content-Type", "application/json") != ESP_OK)
            return OFFLINE;
    } else {
        snprintf(auth, sizeof auth, "Bearer %s", cfg.token);
        if (esp_http_client_set_header(h, "Authorization", auth) != ESP_OK)
            return OFFLINE;
    }
    int len = post ? (int)strlen(post) : 0;
    if (esp_http_client_open(h, len) != ESP_OK ||
        (post && esp_http_client_write(h, post, len) != len) || esp_http_client_fetch_headers(h) < 0)
        return OFFLINE;
    int code = esp_http_client_get_status_code(h);
    if (code == 401 || code == 403)
        return DENIED;
    return code == 200 || code == 206 ? READY : BAD_DATA;
}

static Status json_request(const char *path, const char *post, cJSON **root) {
    esp_http_client_handle_t http;
    Status status = open_http(path, post, &http);
    if (status == READY) {
        char *data = malloc(MAX_JSON + 1);
        status = BAD_DATA;
        if (data) {
            int used = 0;
            while (used < MAX_JSON) {
                int count = esp_http_client_read(http, data + used, MAX_JSON - used);
                if (count < 0) {
                    status = OFFLINE;
                    break;
                }
                if (!count)
                    break;
                used += count;
            }
            data[used] = 0;
            if (esp_http_client_is_complete_data_received(http) &&
                (*root = cJSON_ParseWithOpts(data, NULL, true)))
                status = READY;
            free(data);
        }
    }
    if (http)
        esp_http_client_cleanup(http);
    return status;
}

static Status authenticate(bool refresh) {
    cJSON *payload = cJSON_CreateObject(), *root = NULL;
    if (!payload)
        return BAD_DATA;
    bool ok = refresh ? cJSON_AddStringToObject(payload, "refresh_token", cfg.refresh) != NULL
                      : cJSON_AddStringToObject(payload, "username", user) &&
                            cJSON_AddStringToObject(payload, "password", password);
    char *body = ok ? cJSON_PrintUnformatted(payload) : NULL;
    cJSON_Delete(payload);
    if (!body)
        return BAD_DATA;
    Status status = json_request(refresh ? "auth/refresh" : "auth/login", body, &root);
    cJSON_free(body);
    if (status == READY) {
        const char *token = field(root, "access_token"), *next = field(root, "refresh_token");
        if (!*token || !valid_token(token) || strlen(next) >= sizeof cfg.refresh ||
            !copy(cfg.token, sizeof cfg.token, token))
            status = BAD_DATA;
        else {
            if (*next)
                copy(cfg.refresh, sizeof cfg.refresh, next);
            memset(password, 0, sizeof password);
            memset(user, 0, sizeof user);
            if (!save_config())
                status = STORAGE;
        }
    }
    cJSON_Delete(root);
    return status;
}

static Status lookup(Request job, Result *r) {
    bool lists = job.op == BROWSE;
    char path[128];
    if (lists)
        snprintf(path, sizeof path, "playlists?limit=1&offset=%d", job.index ? job.index - 1 : 0);
    else if (job.playlist)
        snprintf(path, sizeof path, "playlists/%d/songs?limit=1&offset=%d", job.playlist, job.index);
    else
        snprintf(path, sizeof path, "songs?type=local&limit=1&offset=%d&sort=id&order=asc", job.index);
    cJSON *root = NULL;
    Status status = json_request(path, NULL, &root);
    if (status == DENIED && cfg.refresh[0]) {
        status = authenticate(true);
        if (status == READY)
            status = json_request(path, NULL, &root);
    }
    if (status != READY)
        return status;
    cJSON *total = cJSON_GetObjectItemCaseSensitive(root, "total");
    cJSON *items = cJSON_GetObjectItemCaseSensitive(root, lists ? "playlists" : "songs");
    cJSON *first = cJSON_GetArrayItem(items, 0);
    cJSON *id = cJSON_GetObjectItemCaseSensitive(first, "id");
    cJSON *duration = cJSON_GetObjectItemCaseSensitive(first, "duration");
    if (!cJSON_IsNumber(total) || total->valueint < 0 || total->valueint >= 10000000)
        status = BAD_DATA;
    else if (lists && !job.index) {
        r->total = total->valueint + 1;
        strcpy(r->name, "本地曲库");
    } else if (!first)
        status = EMPTY;
    else if (!cJSON_IsNumber(id) || id->valueint <= 0)
        status = BAD_DATA;
    else {
        r->total = total->valueint + (lists ? 1 : 0);
        r->id = id->valueint;
        r->index = job.index;
        r->duration = cJSON_IsNumber(duration) ? duration->valueint : 0;
        utf8_copy(r->name, sizeof r->name, field(first, lists ? "name" : "title"));
        if (!r->name[0])
            strcpy(r->name, "未命名");
        utf8_copy(r->artist, sizeof r->artist, field(first, "artist"));
    }
    cJSON_Delete(root);
    return status;
}

static Status play(Request job, Result *r) {
    char path[128];
    snprintf(path, sizeof path, "songs/%d/play?format=mp3&quality=128&normalize=1&seek=%d", r->id,
             job.seek);
    esp_http_client_handle_t http;
    Status status = open_http(path, NULL, &http);
    if (status == READY)
        status = stream(http, job, &r->seconds);
    if (http)
        esp_http_client_cleanup(http);
    return status;
}

void network_worker(void *unused) {
    // Only the setup server writes connection details during provisioning.
    // During playback stream() lends the HTTP handle to the prefetch task
    // and waits for it to finish before returning ownership here.
    bool initialized = boot_network();
    size_t size = sizeof cfg;
    bool saved = initialized && nvs_get_blob(store, "login", &cfg, &size) == ESP_OK &&
                 size == sizeof cfg && valid_config() && cfg.token[0];
    if (!saved)
        memset(&cfg, 0, sizeof cfg);
    for (;;) {
        Request job = next_request();
        if (job.op == STOP)
            continue;
        Result r = {.generation = job.generation};
        Status status = initialized ? READY : STORAGE;
        if (initialized && (job.op == RECONFIGURE || !cfg.ssid[0])) {
            saved = false;
            status = provision(job);
            job.op = TRACK;
        }
        if (status == READY && !connect_station())
            status = OFFLINE;
        if (status == READY && !cfg.token[0]) {
            status = authenticate(false);
            saved = status == READY;
        }
        if (status == READY)
            status = lookup(job, &r);
        if (status == EMPTY && job.index && job.op == TRACK) {
            job.index = job.seek = 0;
            status = lookup(job, &r);
        }
        if (!saved && (status == READY || status == EMPTY)) {
            saved = save_config();
            if (!saved)
                status = STORAGE;
        }
        if (status == DENIED) {
            memset(user, 0, sizeof user);
            memset(password, 0, sizeof password);
            if (!cfg.token[0])
                memset(&cfg, 0, sizeof cfg);
        }
        if (cancelled())
            continue;
        if (status == READY && job.play) {
            r.status = READY;
            report(&r);
            status = play(job, &r);
        }
        if (status == OFFLINE && (xEventGroupGetBits(signals) & ONLINE)) {
            esp_netif_ip_info_t info;
            if (esp_netif_get_ip_info(station, &info) == ESP_OK && info.ip.addr) {
                snprintf(r.local_ip, sizeof r.local_ip, IPSTR, IP2STR(&info.ip));
                status = SERVICE_UNREACHABLE;
            }
        }
        r.status = status;
        if (!cancelled())
            report(&r);
    }
}
