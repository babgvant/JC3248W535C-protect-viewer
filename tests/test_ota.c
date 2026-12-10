#include "ota_mock.h"
#include "../firmware/main/ota.c"

static esp_partition_t slot={0x480000,"ota_0"};
static esp_app_desc_t app={ESP_APP_DESC_MAGIC_WORD,"protect_viewer","test","today","12:00:00"};
static unsigned char image[6000],written[6000];
static size_t position,cutoff,fragment,written_size;
static int begins,ends,aborts,selects,restarts,confirms,registrations,timeout_reads;
static int write_error,end_error,select_error,begin_error;
static bool have_slot,have_key;
static int64_t clock_step,clock_value;
static const char *auth;
static char response_status[64];
static int image_state;
static void reset(void) {
    memset(image,0,sizeof image);memset(written,0,sizeof written);
    esp_image_header_t header={ESP_IMAGE_HEADER_MAGIC,{0}};
    memcpy(image,&header,sizeof header);
    memcpy(image+sizeof header+sizeof(esp_image_segment_header_t),&app,sizeof app);
    position=written_size=0;cutoff=sizeof image;fragment=17;
    begins=ends=aborts=selects=restarts=confirms=registrations=timeout_reads=0;
    write_error=end_error=select_error=begin_error=0;
    have_slot=have_key=true;clock_step=clock_value=0;
    auth="Bearer test-key";strcpy(response_status,"200 OK");image_state=0;
}
void settings_get(settings_t *s) {memset(s,0,sizeof *s);if(have_key) strcpy(s->token,"test-key");}
static esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r,const char *k,char *out,size_t n) {
    if(!auth||strlen(auth)>=n) return ESP_FAIL;strcpy(out,auth);return ESP_OK;
}
static esp_err_t httpd_resp_set_hdr(httpd_req_t *r,const char *k,const char *v) {return ESP_OK;}
static esp_err_t httpd_resp_set_status(httpd_req_t *r,const char *s) {strcpy(response_status,s);return ESP_OK;}
static esp_err_t httpd_resp_set_type(httpd_req_t *r,const char *s) {return ESP_OK;}
static esp_err_t httpd_resp_sendstr(httpd_req_t *r,const char *s) {return ESP_OK;}
static esp_err_t httpd_resp_send_500(httpd_req_t *r) {return ESP_FAIL;}
static esp_err_t httpd_register_uri_handler(httpd_handle_t s,const httpd_uri_t *u) {registrations++;return ESP_OK;}
static int httpd_req_recv(httpd_req_t *r,char *out,size_t n) {
    if(timeout_reads>0) {timeout_reads--;return HTTPD_SOCK_ERR_TIMEOUT;}
    if(position>=cutoff) return 0;
    if(n>fragment) n=fragment;
    if(n>cutoff-position) n=cutoff-position;
    memcpy(out,image+position,n);position+=n;return (int)n;
}
static const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p) {return have_slot?&slot:NULL;}
static const esp_partition_t *esp_ota_get_running_partition(void) {return &slot;}
static const esp_app_desc_t *esp_app_get_description(void) {return &app;}
static esp_err_t esp_ota_begin(const esp_partition_t *p,size_t n,esp_ota_handle_t *h) {begins++;*h=1;return begin_error;}
static esp_err_t esp_ota_write(esp_ota_handle_t h,const void *data,size_t n) {
    if(write_error) return write_error;
    assert(written_size+n<=sizeof written);memcpy(written+written_size,data,n);written_size+=n;return ESP_OK;
}
static esp_err_t esp_ota_end(esp_ota_handle_t h) {ends++;return end_error;}
static esp_err_t esp_ota_abort(esp_ota_handle_t h) {aborts++;return ESP_OK;}
static esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p) {selects++;return select_error;}
static esp_err_t esp_ota_get_state_partition(const esp_partition_t *p,esp_ota_img_states_t *s) {*s=image_state;return ESP_OK;}
static esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) {confirms++;return ESP_OK;}
static int64_t esp_timer_get_time(void) {int64_t t=clock_value;clock_value+=clock_step;return t;}
static void vTaskDelay(int n) {}
static void esp_restart(void) {restarts++;}
static cJSON *cJSON_CreateObject(void) {return NULL;}
static void cJSON_AddStringToObject(cJSON *o,const char *k,const char *v) {}
static void cJSON_AddNumberToObject(cJSON *o,const char *k,double v) {}
static char *cJSON_PrintUnformatted(cJSON *o) {return NULL;}
static void cJSON_Delete(cJSON *o) {}

int main(void) {
    httpd_req_t r={sizeof image};
    reset();auth=NULL;assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);assert(!strncmp(response_status,"401",3));
    reset();auth="Bearer wrong-key";assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);
    reset();have_key=false;assert(upload(&r)==ESP_FAIL);assert(!begins);
    reset();have_slot=false;assert(upload(&r)==ESP_FAIL);assert(!begins);assert(!strncmp(response_status,"409",3));
    reset();r.content_len=slot.size+1;assert(upload(&r)==ESP_FAIL);assert(!begins);assert(!strncmp(response_status,"413",3));
    reset();r.content_len=3;assert(upload(&r)==ESP_FAIL);assert(!begins);
    r.content_len=sizeof image;
    reset();image[0]=0;assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);
    reset();image[sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)]=0;assert(upload(&r)==ESP_FAIL);assert(!begins);
    reset();image[sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)+offsetof(esp_app_desc_t,project_name)]='X';
    assert(upload(&r)==ESP_FAIL);assert(!begins);
    reset();cutoff=OTA_PREFIX_SIZE-1;assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);
    reset();cutoff=OTA_PREFIX_SIZE+30;assert(upload(&r)==ESP_FAIL);assert(begins==1&&aborts==1&&!ends&&!selects);
    reset();write_error=ESP_FAIL;assert(upload(&r)==ESP_FAIL);assert(aborts==1&&!ends&&!selects);
    reset();begin_error=ESP_FAIL;assert(upload(&r)==ESP_FAIL);assert(begins==1&&!aborts&&!selects);
    reset();end_error=ESP_FAIL;assert(upload(&r)==ESP_FAIL);assert(ends==1&&!aborts&&!selects&&!restarts);
    reset();select_error=ESP_FAIL;assert(upload(&r)==ESP_FAIL);assert(ends==1&&selects==1&&!restarts);
    reset();timeout_reads=4;assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);
    reset();clock_step=OTA_TIMEOUT_US+1;assert(upload(&r)==ESP_FAIL);assert(!begins&&!selects);
    reset();timeout_reads=3;assert(upload(&r)==ESP_OK);assert(restarts==1);
    reset();assert(upload(&r)==ESP_OK);assert(begins==1&&ends==1&&selects==1&&restarts==1&&!aborts);
    assert(written_size==sizeof image&&!memcmp(image,written,sizeof image));
    reset();fragment=4096;assert(upload(&r)==ESP_OK);assert(written_size==sizeof image&&!memcmp(image,written,sizeof image));
    reset();ota_confirm_boot();assert(!confirms);image_state=ESP_OTA_IMG_PENDING_VERIFY;ota_confirm_boot();assert(confirms==1);
    ota_register(NULL);assert(registrations==2);
    puts("OTA handler: 22 scenarios passed");return 0;
}
