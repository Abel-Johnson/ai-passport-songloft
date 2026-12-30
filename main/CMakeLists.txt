idf_component_register(
    SRCS "main.c" "night.c" "network.c" "stream.c" "ahead.c" "view.c"
         "../assets/fonts/night_font.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES setup.html
    REQUIRES bsp esp_event esp_hw_support esp_netif esp_timer esp_wifi
             nvs_flash esp_http_client esp_http_server json esp-libhelix-mp3
)
