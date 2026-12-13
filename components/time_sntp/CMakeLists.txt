idf_component_register(SRCS "time_sntp.c" INCLUDE_DIRS "." REQUIRES esp_event esp_netif esp_timer
                       lwip esp_wifi)
