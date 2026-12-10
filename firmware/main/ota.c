#include "ota.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "settings.h"

#define OTA_BUFFER_SIZE 4096
#define OTA_PREFIX_SIZE (sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)+sizeof(esp_app_desc_t))
#define OTA_TIMEOUT_US (300LL*1000000)

static esp_err_t reject(httpd_req_t *r,const char *status,const char *message) {
    // Discard the connection when an unread upload body remains.
    httpd_resp_set_hdr(r,"Connection","close");
    httpd_resp_set_status(r,status);
    httpd_resp_set_type(r,"text/plain");
    httpd_resp_sendstr(r,message);
    return ESP_FAIL;
}

static bool authorized(httpd_req_t *r) {
    settings_t s; settings_get(&s);
    char supplied[sizeof s.token+8],expected[sizeof supplied];
    if(!s.token[0] || httpd_req_get_hdr_value_str(r,"Authorization",supplied,sizeof supplied)!=ESP_OK) return false;
    snprintf(expected,sizeof expected,"Bearer %s",s.token);
    size_t n=strlen(expected);
    if(strlen(supplied)!=n) return false;
    unsigned difference=0;
    for(size_t i=0;i<n;i++) difference|=(unsigned char)supplied[i]^(unsigned char)expected[i];
    return difference==0;
}

static esp_err_t status(httpd_req_t *r) {
    const esp_partition_t *next=esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *running=esp_ota_get_running_partition();
    const esp_app_desc_t *app=esp_app_get_description();
    char built[40]; snprintf(built,sizeof built,"%s %s",app->date,app->time);
    cJSON *o=cJSON_CreateObject();
    if(!o) return httpd_resp_send_500(r);
    cJSON_AddStringToObject(o,"version",app->version);
    cJSON_AddStringToObject(o,"built",built);
    cJSON_AddStringToObject(o,"partition",running?running->label:"");
    cJSON_AddNumberToObject(o,"max_bytes",next?next->size:0);
    char *body=cJSON_PrintUnformatted(o); cJSON_Delete(o);
    if(!body) return httpd_resp_send_500(r);
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    esp_err_t result=httpd_resp_sendstr(r,body); free(body); return result;
}

static esp_err_t upload(httpd_req_t *r) {
    if(!authorized(r)) return reject(r,"401 Unauthorized","Enter the current encoder key.");
    const esp_partition_t *target=esp_ota_get_next_update_partition(NULL);
    if(!target) return reject(r,"409 Conflict","OTA slots unavailable; install the OTA flash layout over USB first.");
    if(r->content_len<OTA_PREFIX_SIZE) return reject(r,"400 Bad Request","Upload a complete protect_viewer.bin application image.");
    if(r->content_len>target->size) return reject(r,"413 Payload Too Large","Firmware exceeds the OTA slot size.");
    uint8_t *buffer=malloc(OTA_BUFFER_SIZE);
    if(!buffer) return reject(r,"503 Service Unavailable","Insufficient memory for upload.");
    esp_ota_handle_t handle=0; bool active=false;
    size_t received=0,prefix=0; unsigned timeouts=0;
    int64_t deadline=esp_timer_get_time()+OTA_TIMEOUT_US;
    const char *message="Firmware write failed; current firmware remains selected.";
    const char *code="500 Internal Server Error";
    // Read a full app descriptor before erasing or writing the inactive slot.
    while(received<r->content_len) {
        if(esp_timer_get_time()>deadline) {message="Upload timed out; retry.";code="408 Request Timeout";goto failed;}
        size_t capacity=active?OTA_BUFFER_SIZE:OTA_PREFIX_SIZE-prefix;
        size_t remaining=r->content_len-received;
        if(capacity>remaining) capacity=remaining;
        int n=httpd_req_recv(r,(char *)buffer+(active?0:prefix),capacity);
        if(n==HTTPD_SOCK_ERR_TIMEOUT && ++timeouts<=3) continue;
        if(n<=0) {message="Upload interrupted; current firmware remains selected.";code="400 Bad Request";goto failed;}
        timeouts=0; received+=n;
        size_t write_size=n;
        if(!active) {
            prefix+=n;
            if(prefix<OTA_PREFIX_SIZE) continue;
            esp_image_header_t image; esp_app_desc_t app;
            memcpy(&image,buffer,sizeof image);
            memcpy(&app,buffer+sizeof image+sizeof(esp_image_segment_header_t),sizeof app);
            if(image.magic!=ESP_IMAGE_HEADER_MAGIC || app.magic_word!=ESP_APP_DESC_MAGIC_WORD ||
               memcmp(app.project_name,esp_app_get_description()->project_name,sizeof app.project_name)) {
                message="Wrong image; select protect_viewer.bin from this project.";code="400 Bad Request";goto failed;
            }
            if(esp_ota_begin(target,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK) goto failed;
            active=true; write_size=prefix;
        }
        if(esp_ota_write(handle,buffer,write_size)!=ESP_OK) goto failed;
    }
    esp_err_t err=esp_ota_end(handle); active=false; // end consumes the handle even on failure.
    if(err!=ESP_OK) {message="Firmware validation failed; current firmware remains selected.";code="400 Bad Request";goto failed;}
    if(esp_ota_set_boot_partition(target)!=ESP_OK) goto failed;
    free(buffer);
    ESP_LOGI("ota","firmware validated; rebooting into %s",target->label);
    httpd_resp_set_type(r,"text/plain");
    httpd_resp_set_hdr(r,"Connection","close");
    httpd_resp_sendstr(r,"Firmware installed. Rebooting; reload this page in a few seconds.");
    vTaskDelay(pdMS_TO_TICKS(1000)); esp_restart();
    return ESP_OK;
failed:
    if(active) esp_ota_abort(handle);
    free(buffer);
    return reject(r,code,message);
}

void ota_register(httpd_handle_t server) {
    const httpd_uri_t info={.uri="/api/ota",.method=HTTP_GET,.handler=status};
    const httpd_uri_t update={.uri="/api/ota",.method=HTTP_POST,.handler=upload};
    ESP_ERROR_CHECK(httpd_register_uri_handler(server,&info));
    ESP_ERROR_CHECK(httpd_register_uri_handler(server,&update));
}

void ota_confirm_boot(void) {
    esp_ota_img_states_t state;
    const esp_partition_t *running=esp_ota_get_running_partition();
    if(running && esp_ota_get_state_partition(running,&state)==ESP_OK && state==ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
        ESP_LOGI("ota","startup checks passed; firmware confirmed");
    }
}
