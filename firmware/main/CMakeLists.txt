if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    message(FATAL_ERROR "OTA firmware requires CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y. Enable app rollback under Bootloader config in idf.py menuconfig.")
endif()

idf_component_register(SRCS "main.c" "board.c" "multipart.c" "viewer_state.c" "font.c" "font_data.c" "settings.c" "ui.c" "web.c" "ota.c"
    INCLUDE_DIRS "." EMBED_FILES "testcard.jpg"
    REQUIRES app_update esp_app_format esp_wifi esp_http_client esp_http_server esp_event nvs_flash esp_netif esp_timer esp_lcd esp_driver_spi esp_driver_i2c esp_driver_ledc mbedtls espressif__cjson)
