#pragma once
#include "esp_http_server.h"

// Register authenticated application-image uploads and public update status.
void ota_register(httpd_handle_t server);
// Confirm a pending OTA image after the display and application tasks start.
void ota_confirm_boot(void);
