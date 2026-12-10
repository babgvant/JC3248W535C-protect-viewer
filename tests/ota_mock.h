#pragma once
// Host-only SDK surface for exercising the actual OTA HTTP handler.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERROR_CHECK(x) assert((x)==ESP_OK)
#define ESP_LOGI(...) ((void)0)
#define HTTPD_SOCK_ERR_TIMEOUT -3
#define HTTP_GET 0
#define HTTP_POST 1
#define pdMS_TO_TICKS(x) (x)
#define ESP_IMAGE_HEADER_MAGIC 0xe9
#define ESP_APP_DESC_MAGIC_WORD 0xabcd5432
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffe
#define ESP_OTA_IMG_PENDING_VERIFY 1
typedef struct {size_t content_len;} httpd_req_t;
typedef void *httpd_handle_t;
typedef struct {const char *uri;int method;esp_err_t (*handler)(httpd_req_t *);} httpd_uri_t;
typedef struct {size_t size;char label[17];} esp_partition_t;
typedef struct {uint8_t magic;uint8_t rest[23];} esp_image_header_t;
typedef struct {uint32_t address,length;} esp_image_segment_header_t;
typedef struct {uint32_t magic_word;char project_name[32],version[32],date[16],time[16];} esp_app_desc_t;
typedef int esp_ota_handle_t;
typedef int esp_ota_img_states_t;
typedef struct {int unused;} cJSON;
static esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *,const char *,char *,size_t);
static esp_err_t httpd_resp_set_hdr(httpd_req_t *,const char *,const char *);
static esp_err_t httpd_resp_set_status(httpd_req_t *,const char *);
static esp_err_t httpd_resp_set_type(httpd_req_t *,const char *);
static esp_err_t httpd_resp_sendstr(httpd_req_t *,const char *);
static esp_err_t httpd_resp_send_500(httpd_req_t *);
static esp_err_t httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t *);
static int httpd_req_recv(httpd_req_t *,char *,size_t);
static const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
static const esp_partition_t *esp_ota_get_running_partition(void);
static const esp_app_desc_t *esp_app_get_description(void);
static esp_err_t esp_ota_begin(const esp_partition_t *,size_t,esp_ota_handle_t *);
static esp_err_t esp_ota_write(esp_ota_handle_t,const void *,size_t);
static esp_err_t esp_ota_end(esp_ota_handle_t);
static esp_err_t esp_ota_abort(esp_ota_handle_t);
static esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
static esp_err_t esp_ota_get_state_partition(const esp_partition_t *,esp_ota_img_states_t *);
static esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
static int64_t esp_timer_get_time(void);
static void vTaskDelay(int);
static void esp_restart(void);
static cJSON *cJSON_CreateObject(void);
static void cJSON_AddStringToObject(cJSON *,const char *,const char *);
static void cJSON_AddNumberToObject(cJSON *,const char *,double);
static char *cJSON_PrintUnformatted(cJSON *);
static void cJSON_Delete(cJSON *);
