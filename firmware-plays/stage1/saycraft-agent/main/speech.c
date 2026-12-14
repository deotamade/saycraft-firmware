/* SPDX-License-Identifier: Apache-2.0 */
#include "speech.h"
#include "minimax_endpoints.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "creds.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

enum {
    SPEECH_CONNECTED = BIT0,
    SPEECH_STARTED = BIT1,
    SPEECH_FINISHED = BIT2,
    SPEECH_FAILED = BIT3,
    SPEECH_FRAME_BYTES = 64 * 1024,
    SPEECH_MAX_SAMPLES = 60 * 16000,
    SPEECH_IO_MS = 5000,
    SPEECH_FINISH_MS = 45000,
    SPEAKER_PEAK = 9000,
};

/* The round badge amplifier crackles on full-scale PCM. Recover gain gradually at 16 kHz. */
static const float speaker_release = 0.99985f;

struct saycraft_speech {
    esp_websocket_client_handle_t client;
    EventGroupHandle_t events;
    saycraft_audio_sink_t output;
    void *context;
    atomic_int error;
    const char *voice_id;
    bool (*canceled)(void *);
    char *frame;
    size_t used, samples;
    float peak_envelope;
    bool started;
};

static unsigned hex_digit(unsigned char digit)
{
    if (digit >= '0' && digit <= '9') return digit - '0';
    digit |= 32;
    return digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : 16;
}

static esp_err_t output_pcm(saycraft_speech_t *session, const char *encoded, const char *end)
{
    if ((end - encoded) % 4) return ESP_ERR_INVALID_RESPONSE;
    int16_t block[256];
    size_t used = 0;
    for (const char *p = encoded; p < end; p += 4) {
        const unsigned a = hex_digit(p[0]), b = hex_digit(p[1]), c = hex_digit(p[2]), d = hex_digit(p[3]);
        if ((a | b | c | d) >= 16) return ESP_ERR_INVALID_RESPONSE;
        const int16_t sample = (int16_t)((c << 12) | (d << 8) | (a << 4) | b);
        const int peak = abs(sample);
        const float envelope = session->peak_envelope * speaker_release;
        session->peak_envelope = peak > envelope ? peak : envelope;
        block[used++] = session->peak_envelope > SPEAKER_PEAK
            ? (int16_t)(sample * (SPEAKER_PEAK / session->peak_envelope)) : sample;
        if (used == sizeof(block) / sizeof(*block) || p + 4 == end) {
            if (session->samples + used > SPEECH_MAX_SAMPLES) return ESP_ERR_INVALID_SIZE;
            esp_err_t err = session->output(block, used, session->context);
            if (err != ESP_OK) return err;
            session->samples += used;
            used = 0;
        }
    }
    return ESP_OK;
}

static esp_err_t receive_message(saycraft_speech_t *session)
{
    char metadata[1024];
    const char *json = session->frame;
    const char *encoded = strstr(json, "\"audio\"");
    const char *end = NULL;
    if (encoded) {
        encoded += sizeof("\"audio\"") - 1;
        encoded += strspn(encoded, " \t\r\n");
        if (*encoded++ != ':') return ESP_ERR_INVALID_RESPONSE;
        encoded += strspn(encoded, " \t\r\n");
        if (*encoded++ != '"') return ESP_ERR_INVALID_RESPONSE;
        end = strchr(encoded, '"');
        if (!end) return ESP_ERR_INVALID_RESPONSE;
        const size_t lead = encoded - json, suffix = strlen(end) + 1;
        if (lead + suffix > sizeof(metadata)) return ESP_ERR_INVALID_SIZE;
        memcpy(metadata, json, lead);
        memcpy(metadata + lead, end, suffix);
        json = metadata;
    }

    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    const char *event = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "event"));
    cJSON *status = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(root, "base_resp"), "status_code");
    esp_err_t err = ESP_OK;
    if ((cJSON_IsNumber(status) && status->valuedouble != 0) || (event && !strcmp(event, "task_failed"))) {
        ESP_LOGW("saycraft", "WebSocket synthesis provider status=%d", cJSON_IsNumber(status) ? status->valueint : -1);
        err = ESP_ERR_INVALID_RESPONSE;
    } else if (encoded && end > encoded) {
        err = output_pcm(session, encoded, end);
    }
    if (err == ESP_OK && event) {
        if (!strcmp(event, "connected_success")) xEventGroupSetBits(session->events, SPEECH_CONNECTED);
        else if (!strcmp(event, "task_started")) xEventGroupSetBits(session->events, SPEECH_STARTED);
        else if (!strcmp(event, "task_finished")) {
            if (session->samples) xEventGroupSetBits(session->events, SPEECH_FINISHED);
            else err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    cJSON_Delete(root);
    return err;
}

static esp_err_t receive_frame(saycraft_speech_t *session, const esp_websocket_event_data_t *data)
{
    /* ESP-IDF can split a frame between callbacks; continuation frames share the JSON message. */
    if (data->op_code == 1 && data->payload_offset == 0) session->used = 0;
    else if (data->op_code != 0 && data->op_code != 1) return ESP_OK;
    if (data->data_len < 0 || (size_t)data->data_len >= SPEECH_FRAME_BYTES - session->used) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (data->data_len) {
        memcpy(session->frame + session->used, data->data_ptr, data->data_len);
        session->used += data->data_len;
    }
    if (!data->fin || data->payload_offset + data->data_len != data->payload_len) return ESP_OK;
    session->frame[session->used] = 0;
    esp_err_t err = receive_message(session);
    session->used = 0;
    return err;
}

static void speech_event(void *context, esp_event_base_t base, int32_t event, void *data)
{
    (void)base;
    saycraft_speech_t *session = context;
    if (atomic_load(&session->error) != ESP_OK) return;
    esp_err_t err = ESP_OK;
    if (event == WEBSOCKET_EVENT_DATA) {
        err = receive_frame(session, data);
    } else if (event == WEBSOCKET_EVENT_ERROR || event == WEBSOCKET_EVENT_DISCONNECTED ||
               event == WEBSOCKET_EVENT_CLOSED || event == WEBSOCKET_EVENT_FINISH) {
        if (!(xEventGroupGetBits(session->events) & SPEECH_FINISHED)) err = ESP_FAIL;
    }
    if (err != ESP_OK) {
        atomic_store(&session->error, err);
        xEventGroupSetBits(session->events, SPEECH_FAILED);
    }
}

static bool speech_canceled(const saycraft_speech_t *session)
{
    return session->canceled && session->canceled(session->context);
}

static esp_err_t send_json(saycraft_speech_t *session, const char *json)
{
    esp_err_t err = atomic_load(&session->error);
    if (err != ESP_OK) return err;
    if (speech_canceled(session)) return ESP_ERR_INVALID_STATE;
    const int size = (int)strlen(json);
    return esp_websocket_client_send_text(session->client, json, size, pdMS_TO_TICKS(SPEECH_IO_MS)) == size
        ? ESP_OK : ESP_FAIL;
}

static esp_err_t await(saycraft_speech_t *session, EventBits_t event, int timeout_ms)
{
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout_ms);
    const TickType_t slice = pdMS_TO_TICKS(40);
    while (!speech_canceled(session)) {
        const int32_t remaining = (int32_t)(deadline - xTaskGetTickCount());
        if (remaining <= 0) return ESP_ERR_TIMEOUT;
        const TickType_t wait = session->canceled && remaining > slice ? slice : (TickType_t)remaining;
        const EventBits_t result = xEventGroupWaitBits(session->events, event | SPEECH_FAILED,
                                                      pdFALSE, pdFALSE, wait);
        if (result & SPEECH_FAILED) return atomic_load(&session->error);
        if (result & event) return ESP_OK;
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t saycraft_speech_open(saycraft_speech_t **out, const char *voice_id, bool (*canceled)(void *),
                              saycraft_audio_sink_t output, void *context)
{
    *out = NULL;
    char key[SAYCRAFT_CRED_MAX];
    esp_err_t err = saycraft_minimax_load_key(key);
    if (err != ESP_OK) return err;
    char header[SAYCRAFT_CRED_MAX + 32];
    snprintf(header, sizeof(header), "Authorization: Bearer %s\r\n", key);
    saycraft_speech_t *session = calloc(1, sizeof(*session));
    if (!session) return ESP_ERR_NO_MEM;
    atomic_init(&session->error, ESP_OK);
    session->voice_id = voice_id;
    session->canceled = canceled;
    session->output = output;
    session->context = context;
    session->events = xEventGroupCreate();
    session->frame = heap_caps_malloc(SPEECH_FRAME_BYTES, MALLOC_CAP_SPIRAM);
    const esp_websocket_client_config_t config = {
        .uri = SAYCRAFT_MINIMAX_TTS,
        .headers = header,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_reconnect = true,
        .network_timeout_ms = SPEECH_IO_MS,
        .buffer_size = 1024,
        .task_stack = 7168,
        .task_prio = 3,
    };
    if (session->events && session->frame) session->client = esp_websocket_client_init(&config);
    if (!session->client) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) err = esp_websocket_register_events(session->client, WEBSOCKET_EVENT_ANY, speech_event, session);
    if (err == ESP_OK) err = esp_websocket_client_start(session->client);
    if (err == ESP_OK) *out = session;
    else saycraft_speech_close(session);
    return err;
}

static esp_err_t start_synthesis(saycraft_speech_t *session)
{
    esp_err_t err = await(session, SPEECH_CONNECTED, SPEECH_IO_MS);
    if (err == ESP_OK) {
        char message[256];
        const int size = snprintf(message, sizeof(message),
            "{\"event\":\"task_start\",\"model\":\"speech-2.8-turbo\",\"language_boost\":\"auto\","
            "\"voice_setting\":{\"voice_id\":\"%s\"},"
            "\"audio_setting\":{\"sample_rate\":16000,\"format\":\"pcm\",\"channel\":1}}", session->voice_id);
        err = size > 0 && size < sizeof(message) ? send_json(session, message) : ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK) err = await(session, SPEECH_STARTED, SPEECH_IO_MS);
    if (err == ESP_OK) session->started = true;
    return err;
}

esp_err_t saycraft_speech_send(saycraft_speech_t *session, const char *fragment)
{
    if (!session->started) {
        esp_err_t err = start_synthesis(session);
        if (err != ESP_OK) return err;
    }
    cJSON *message = cJSON_CreateObject();
    if (!message) return ESP_ERR_NO_MEM;
    char *json = cJSON_AddStringToObject(message, "event", "task_continue") &&
                 cJSON_AddStringToObject(message, "text", fragment) ? cJSON_PrintUnformatted(message) : NULL;
    cJSON_Delete(message);
    if (!json) return ESP_ERR_NO_MEM;
    esp_err_t err = send_json(session, json);
    cJSON_free(json);
    return err;
}

esp_err_t saycraft_speech_finish(saycraft_speech_t *session)
{
    esp_err_t err = send_json(session, "{\"event\":\"task_finish\"}");
    return err == ESP_OK ? await(session, SPEECH_FINISHED, SPEECH_FINISH_MS) : err;
}

void saycraft_speech_close(saycraft_speech_t *session)
{
    if (!session) return;
    if (session->client) esp_websocket_client_destroy(session->client);
    if (session->events) vEventGroupDelete(session->events);
    free(session->frame);
    free(session);
}
