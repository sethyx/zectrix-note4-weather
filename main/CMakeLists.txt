idf_component_register(
    SRCS
        "app_main.cc"
        "espnow_sync.cc"
        "ota_server.cc"
        "sleep_scheduler.cc"
    INCLUDE_DIRS "."
    REQUIRES
        app_update
        esp_event
        esp_http_server
        esp_netif
        esp_timer
        esp_wifi
        nvs_flash
        zectrix_epd
        zectrix_power
        zectrix_protocol
        zectrix_ui
)

target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
