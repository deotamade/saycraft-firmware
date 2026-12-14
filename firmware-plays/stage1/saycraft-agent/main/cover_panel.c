/* SPDX-License-Identifier: Apache-2.0 */
#include "cover_panel.h"
#include "lookup.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

enum { PORT = 8080, TOKEN_BYTES = 33, UPLOAD_BYTES = 160 * 1024 };

extern const char cover_page[] asm("_binary_cover_panel_html_start");

static httpd_handle_t server;
static QueueHandle_t result;
static int64_t deadline;
static atomic_bool closed;
static bool accepted;
static char token[TOKEN_BYTES];

bool saycraft_cover_panel_expired(void)
{
    return atomic_load(&closed) || esp_timer_get_time() >= deadline;
}

static esp_err_t page(httpd_req_t *req)
{
    if (saycraft_cover_panel_expired())
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Upload session ended");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, cover_page);
}

static esp_err_t upload(httpd_req_t *req)
{
    char supplied[TOKEN_BYTES];
    if (saycraft_cover_panel_expired() ||
        httpd_req_get_hdr_value_str(req, "X-Cover-Token", supplied, sizeof(supplied)) != ESP_OK ||
        strcmp(supplied, token))
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Scan the current badge code");
    if (req->content_len == 0 || req->content_len > UPLOAD_BYTES)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Image too large");
    if (accepted)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Cover already submitted");

    uint8_t *jpeg = heap_caps_malloc(req->content_len, MALLOC_CAP_SPIRAM);
    if (!jpeg) return httpd_resp_send_500(req);
    size_t received = 0;
    const int64_t limit = esp_timer_get_time() + 8000000;
    while (received < req->content_len && esp_timer_get_time() < limit) {
        int count = httpd_req_recv(req, (char *)jpeg + received, req->content_len - received);
        if (count <= 0) break;
        received += count;
    }
    uint16_t *pixels = received == req->content_len ? saycraft_decode_cover(jpeg, received) : NULL;
    free(jpeg);
    if (!pixels) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Could not open JPEG");

    if (saycraft_cover_panel_expired() || xQueueSend(result, &pixels, 0) != pdPASS) {
        free(pixels);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Upload session ended");
    }
    accepted = true;
    return httpd_resp_sendstr(req, "Cover accepted");
}

uint16_t *saycraft_cover_panel_take(void)
{
    uint16_t *pixels = NULL;
    if (result) xQueueReceive(result, &pixels, 0);
    return pixels;
}

void saycraft_cover_panel_close(void)
{
    atomic_store(&closed, true);
    if (server) {
        if (httpd_stop(server) != ESP_OK) return;
        server = NULL;
    }
    free(saycraft_cover_panel_take());
    if (result) vQueueDelete(result);
    result = NULL;
    token[0] = 0;
}

static lv_obj_t *center_text(lv_obj_t *parent, const char *text, int width, int y)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(label, width);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

lv_obj_t *saycraft_cover_panel_open(const char *ip, lv_event_cb_t close_button)
{
    if (server || !ip[0]) return NULL;
    result = xQueueCreate(1, sizeof(uint16_t *));
    if (!result) return NULL;
    snprintf(token, sizeof(token), "%08lx%08lx%08lx%08lx", (unsigned long)esp_random(),
             (unsigned long)esp_random(), (unsigned long)esp_random(), (unsigned long)esp_random());
    deadline = esp_timer_get_time() + 180000000;
    accepted = false;
    atomic_store(&closed, false);
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = PORT;
    config.ctrl_port += 1;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    config.max_open_sockets = 3;
    config.stack_size = 8192;
    const httpd_uri_t pages[] = {
        { .uri = "/", .method = HTTP_GET, .handler = page },
        { .uri = "/cover", .method = HTTP_POST, .handler = upload },
    };
    if (httpd_start(&server, &config) != ESP_OK ||
        httpd_register_uri_handler(server, &pages[0]) != ESP_OK ||
        httpd_register_uri_handler(server, &pages[1]) != ESP_OK) {
        saycraft_cover_panel_close();
        return NULL;
    }

    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_text_color(screen, lv_color_white(), 0);
    lv_obj_t *title = center_text(screen, "Upload cover", 215, 54);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    center_text(screen, "Scan on the same Wi-Fi", 234, 85);

    char address[80];
    const int length = snprintf(address, sizeof(address), "http://%s:%u/#%s", ip, PORT, token);
    lv_obj_t *code = lv_qrcode_create(screen, 148, lv_color_black(), lv_color_white());
    if (!code || length < 0 || (size_t)length >= sizeof(address) || lv_qrcode_update(code, address, length) != LV_RES_OK) {
        lv_obj_del(screen);
        saycraft_cover_panel_close();
        return NULL;
    }
    lv_obj_align(code, LV_ALIGN_TOP_MID, 0, 109);
    lv_obj_set_style_border_color(code, lv_color_white(), 0);
    lv_obj_set_style_border_width(code, 5, 0);
    lv_obj_t *back = lv_btn_create(screen);
    lv_obj_set_size(back, 104, 42);
    lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 275);
    lv_obj_add_event_cb(back, close_button, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(back);
    lv_label_set_text(label, "Back");
    lv_obj_center(label);
    return screen;
}
