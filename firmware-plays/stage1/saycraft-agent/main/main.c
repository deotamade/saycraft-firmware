/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Saycraft Agent: speak to the badge, get an answer or a generated Lua app.
 *
 * Surfaces: the conversation screen (voice-reactive orb) and the generated-app screen (a full
 * 360x360 Lua canvas). Push-to-talk owns the power key while Saycraft owns the foreground; the
 * platform keeps its own key handling whenever a menu, the control center or the Wi-Fi page owns
 * input.
 *
 * The worker publishes its reply through the result queue. The queue carries only the turn and result.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "board_pins.h"
#include "cover_panel.h"
#include "decide.h"
#include "key.h"
#include "minimax.h"
#include "plan.h"
#include "orb.h"
#ifdef SAYCRAFT_ORB_BENCH
#include "orb_bench.h"
#endif
#include "scene.h"
#ifdef SAYCRAFT_JS_FIRMWARE
#include "js_runtime.h"
#include "reminders.h"
#include "standby.h"
#include "esp_wifi.h"
#include "esp_pm.h"
#endif
#include "speech.h"
#include "sdgoods_board.h"
#include "sdgoods_cc.h"
#include "sdgoods_input.h"
#ifdef SAYCRAFT_VOICE_BENCH
#include "sdgoods_tap.h"
#endif
#include "sugarat_audio.h"
#include "sugarat_wifi_ui.h"
#include "typewriter.h"

enum {
    RECORD_MS = 8000,
    RECORDER_MIC_SHIFT = 15,
    MIN_SAMPLES = 4000,
    WORKER_STACK_BYTES = 32 * 1024,
    FRAME_INTERVAL_US = 33333,
    ORB_STRIP_ROWS = 24,
    WIFI_POLL_US = 200000,
    ARC_X = 36,
    ARC_Y = 10,
    ARC_W = ORB_SIZE - 2 * ARC_X,
    ARC_H = 66,
    ARC_SOURCE_W = 250,
    ARC_SOURCE_H = 32,
    ARC_PHASES = 3,
    CAPTION_USER_US = 1100000,
    ACK_TRANSCRIPT_LEAD_MS = 550,
    THINK_PROMPT_US = 4000000,
    CREATION_PROMPT_US = 5000000,
    DWELL_US = 1200000,
    WELCOME_CARD_US = 6500000,
    VOICE_NAME_FADE_IN_US = 240000,
    VOICE_NAME_HOLD_US = 1000000,
    VOICE_NAME_FADE_OUT_US = 460000,
#ifdef SAYCRAFT_JS_FIRMWARE
    SCENE_SOUND_INTERVAL_US = 55000,
    ORB_STANDBY_US = 5000000,
    ORB_STATIC_US = 120000000,
    DISPLAY_VERY_DIM_US = 300000000,
    COVER_IDLE_US = 15000000,
    APP_IDLE_US = 20000000,
    STANDBY_BACKLIGHT = 22,
    APP_IDLE_BACKLIGHT = 30,
    VERY_DIM_BACKLIGHT = 8,
#else
    SCENE_SOUND_INTERVAL_US = 160000,
#endif
};

/* Capture ownership: a new capture waits until the matching stop event has arrived. */
typedef enum { CAP_FREE, CAP_ACTIVE, CAP_STOPPING } cap_t;
typedef enum { PHASE_IDLE, PHASE_LISTENING, PHASE_WORKING } phase_t;

typedef struct {
    uint32_t turn;
    esp_err_t err;
    bool repaired;
} event_t;

typedef enum {
    VOICE_TEXT, VOICE_ACK, VOICE_PRECONNECT, VOICE_WARM_ACK, VOICE_PROGRESS, VOICE_FINISH, VOICE_STOP,
#ifdef SAYCRAFT_JS_FIRMWARE
    VOICE_PREPARE_REMINDER, VOICE_REMINDER,
#endif
} voice_job_kind_t;
typedef enum { PROGRESS_THINK, PROGRESS_APP, PROGRESS_IMAGE, PROGRESS_WEATHER, PROGRESS_INITIAL } progress_kind_t;

typedef struct {
    voice_job_kind_t kind;
    uint32_t turn, generation;
    progress_kind_t progress;
    uint32_t expires_ms;
    unsigned phrase;
    char text[SAYCRAFT_TEXT_MAX];
} voice_job_t;

typedef enum { APP_AUDIO_IDLE, APP_AUDIO_TONE, APP_AUDIO_RECORD, APP_AUDIO_PLAY } app_audio_t;

/* A generated result that reached the screen and still owes the user its spoken completion. */
typedef enum { COMPLETION_NONE, COMPLETION_APP, COMPLETION_COVER } completion_t;

typedef struct {
    char text[SAYCRAFT_TEXT_MAX];
} caption_update_t;

typedef struct {
    caption_update_t latest;
    saycraft_typewriter_t writer;
    char line[96];
    int64_t expires_us;
} caption_t;

static const float ARC_RADIUS = 157.0f;
static const float LISTENING_RADIUS = 0.76f;
static const float LISTENING_HEARTBEAT = 0.012f;
static const struct { const char *id, *name; } VOICES[] = {
    { "English_FriendlyPerson", "Friendly" },
    { "English_expressive_narrator", "Narrator" },
    { "female-tianmei", "Sweet" },
    { "male-qn-qingse", "Youthful" },
};
static const char *const PROGRESS_PHRASES[] = {
    "One moment.", "I'm on it.", "Give me a moment.", "Still working on it.",
};
enum { VOICE_COUNT = sizeof(VOICES) / sizeof(*VOICES),
       PROGRESS_PHRASE_COUNT = sizeof(PROGRESS_PHRASES) / sizeof(*PROGRESS_PHRASES) };
static const char WELCOME_SPEECH[] =
    "Hi, I'm Saycraft. Hold the power button to talk, then release to send. "
    "Tell me what you'd like to make, and I'll build it for your badge.";
static const char POWER_TIP_EN[] = "Hold power to talk";
static const char APP_REPAIR_SPEECH[] = "This app is a bit complex. I'll try once more.";
static const char APP_FAILURE_SPEECH[] =
    "This app is a bit complex. Visit sugarat.ai for the developer skill or browse the play community.";
static const char RETRY_SPEECH[] = "I didn't catch that. Hold the power button and try again.";
/* Spoken once a generated result is on screen, in the language of the request that produced it. */
static const char APP_READY_SPEECH[] = "Your app is ready. I've opened it for you.";
static const char COVER_READY_SPEECH[] = "Your picture is ready. It now fills the screen.";

static const orb_params_t ORB_PARAMS = {
    .kick = 0.4f, .chaos = 0.0f, .restore = 1.0f, .flow = 2.9f, .grain = 0.15f, .radius = 0.96f,
};

extern const uint8_t orb_texture_start[] asm("_binary_orb_texture_bin_start");
extern void __real_sdgoods_power_key_poll(void);

static sugarat_wifi_t *wifi;
static orb_t *orb;
static uint16_t *framebuffer;
static lv_img_dsc_t frame_dsc, cover_dsc;
static lv_obj_t *cover_screen, *cover_image, *cover_panel;
static saycraft_panel_t pending_device_panel;
static uint16_t *cover_pixels;
static bool on_cover;
static lv_obj_t *conv, *app, *orb_image, *canvas, *network, *voice_name_label;
LV_FONT_DECLARE(saycraft_caption_font);
LV_FONT_DECLARE(saycraft_voice_font);
bool saycraft_caption_font_init(void);
bool saycraft_voice_font_init(void);
static uint8_t *status_arc;
static lv_obj_t *arc_canvas;
static lv_color_t *arc_pixels;
static const char *arc_label;
static float arc_opacity;
static bool arc_has_mask;
static QueueHandle_t results, audio_events, voice_jobs, transcript_updates, speech_updates;
static SemaphoreHandle_t voice_audio_lock;
static caption_t transcript_caption, speech_caption;
static caption_update_t speech_text;
static TaskHandle_t worker;
static saycraft_key_t key;
static phase_t phase;
static cap_t capture;
static app_audio_t app_audio;
static int16_t *app_clip;
static size_t app_clip_samples;
static bool app_audio_stop, app_audio_abandon, app_audio_error;
static saycraft_reply_t *reply;      /* PSRAM; written by the worker, read after its result */
static char *lua_stage;              /* PSRAM staging for the validated app */
static char *current_lua;            /* PSRAM; last installed app source */
#ifdef SAYCRAFT_JS_FIRMWARE
static bool app_mic_monitoring, app_mic_attempted, rain_playing;
static lv_obj_t *reminder_label;
static saycraft_reminder_clock_t reminder_clock = { .minute = -1 };
static uint32_t reminder_shown, reminder_voice_id, prepare_id;
static unsigned prepare_voice;
static bool reminder_waiting_audio, wifi_ever_ready;
typedef enum { DISPLAY_ACTIVE, DISPLAY_STANDBY, DISPLAY_COVER_IDLE, DISPLAY_APP_IDLE } display_power_t;
static display_power_t display_power;
static uint8_t normal_backlight;
static wifi_ps_type_t normal_wifi_ps, applied_wifi_ps;
static bool wifi_ps_overridden, standby_static, display_very_dim;
static esp_pm_lock_handle_t active_cpu;
static int64_t reminder_hide_us, reminder_retry_us, prepare_retry_us, clock_poll_us, active_us;
static atomic_uint reminder_cached_id;
static atomic_int reminder_voice_result;
static bool current_bottle;          /* Stored with the installed app source. */
#endif
static atomic_bool voice_busy;
static atomic_uint voice_generation = 1;
static atomic_uint progress_turn, progress_pending, selected_voice;
static progress_kind_t progress_kind;
static int64_t next_progress_us;
static unsigned last_progress_phrase, requested_voice;
static bool preview_voice;
static int64_t voice_name_started_us;
static atomic_uint transcript_started_ms;
static _Atomic(const char *) last_retry_speech = RETRY_SPEECH;
static _Atomic(const char *) app_repair_speech = APP_REPAIR_SPEECH;
static _Atomic(const char *) app_failure_speech = APP_FAILURE_SPEECH;
static _Atomic(const char *) app_ready_speech = APP_READY_SPEECH;
static _Atomic(const char *) cover_ready_speech = COVER_READY_SPEECH;
static atomic_int voice_error;
static int64_t released_us;
static bool speech_timed;
static uint32_t turn_id;
static atomic_uint worker_turn;
static uint32_t worker_voice_generation;
static int16_t *turn_pcm;
static size_t turn_samples;
static char *worker_transcript_text;
static bool worker_repairs_app, app_retry_pending, app_failure_pending;
static const char *app_retry_diagnostic;
static char *app_retry_source;
static bool turn_in_flight, ignore_turn_result, interrupted_press;
static atomic_int turn_stage;
static atomic_uint stage_started_ms;
static bool on_app, have_scene, send_pending, listening, recording_ready;
static uint32_t scene_elapsed_ms;
static int64_t last_frame_us, next_frame_us, last_tick_us, dwell_until_us, next_wifi_check_us;
static int64_t next_scene_sound_us;
static bool wifi_restoring, wifi_ready, ack_prepared, retry_pending;
static saycraft_idle_t idle_state;
static saycraft_idle_message_t idle_message;
static int64_t welcome_until_us;
static completion_t completion_pending;
static const char *notice;

static bool build_status_arc(const char *label, bool animated, const lv_font_t *font, bool lower);
static void close_cover_panel(lv_event_t *event);
static bool input_blocked(void);
static void update_progress_voice(int64_t now);

#ifdef SAYCRAFT_VOICE_BENCH
static int16_t *bench_pcm;
static atomic_uint bench_count;
static atomic_bool bench_busy;
static int64_t bench_serial_deadline;
static atomic_uchar recorder_bench_command;
static int64_t bench_key_until_us;
static unsigned bench_reject_apps;
static atomic_uint scene_bench_packet;

/* The USB console calls this between packets so a partial test utterance can expire. */
bool saycraft_bench_serial_poll(void)
{
    if (!bench_serial_deadline) return false;
    if (esp_timer_get_time() < bench_serial_deadline) return true;
    bench_serial_deadline = 0;
    atomic_store(&bench_busy, false);
    return false;
}

/* Test-only USB input for a completed microphone recording. */
bool saycraft_bench_serial_byte(uint8_t byte)
{
    static size_t length, position;
    static unsigned header;
    static bool receiving;
    static unsigned touch_bytes, touch_data;
    if (touch_bytes) {
        touch_data |= (unsigned)byte << ((3 - touch_bytes) * 8);
        if (!--touch_bytes && touch_data < (1u << 20))
            atomic_store(&scene_bench_packet, touch_data | (1u << 20));
        return true;
    }
    if (receiving && !saycraft_bench_serial_poll()) {
        receiving = false;
        bench_serial_deadline = 0;
    }
    if (!receiving && byte == '~') {
        touch_bytes = 3;
        touch_data = 0;
        return true;
    }
    if (!receiving) {
#ifdef SAYCRAFT_SERVICE_BENCH
        if (byte == '>' || byte == 'J') {
#else
        if (byte == '>' || byte == '!' || byte == '^' || byte == '&' || byte == '*' || byte == '%' || byte == '[' || byte == ']' || byte == '}' || byte == '<' || byte == '+' || byte == '(' || byte == ')' || byte == ':' || byte == ';') {
#endif
            atomic_store(&recorder_bench_command, byte);
            return true;
        }
        if (byte != '@' || !bench_pcm || atomic_exchange(&bench_busy, true)) return false;
        length = position = header = 0;
        receiving = true;
        bench_serial_deadline = esp_timer_get_time() + 2000000;
        return true;
    }
    bench_serial_deadline = esp_timer_get_time() + 2000000;
    if (header < 4) {
        length |= (size_t)byte << (8 * header++);
        if (header == 4 && (length < 2 * MIN_SAMPLES || length > RECORD_MS * 32 || length % 2)) {
            receiving = false;
            bench_serial_deadline = 0;
            atomic_store(&bench_busy, false);
        }
    } else {
        ((uint8_t *)bench_pcm)[position++] = byte;
        if (position == length) {
            atomic_store(&bench_count, length / 2);
            receiving = false;
            bench_serial_deadline = 0;
        }
    }
    return true;
}
#endif

static void *psram_alloc(size_t bytes)
{
    return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static size_t append_caption(char *dest, size_t used, const char *text)
{
    const size_t available = SAYCRAFT_TEXT_MAX - 1 - used;
    size_t bytes = strlen(text);
    if (bytes > available) {
        bytes = available;
        while (bytes && ((unsigned char)text[bytes] & 0xc0) == 0x80) bytes--;
    }
    for (size_t i = 0; i < bytes; i++) {
        const unsigned char byte = (unsigned char)text[i];
        dest[used+i] = byte < ' ' ? ' ' : (char)byte;
    }
    dest[used+bytes] = 0;
    return used+bytes;
}

static void worker_transcript(const char *text, void *user)
{
    const uint32_t generation = *(const uint32_t *)user;
    if (generation != atomic_load(&voice_generation)) return;
    snprintf(worker_transcript_text, SAYCRAFT_TRANSCRIPT_MAX + 1, "%s", text);
    caption_update_t update = {0};
    append_caption(update.text, 0, text);
    xQueueOverwrite(transcript_updates, &update);
    unsigned pending = 0;
    const unsigned now_ms = (unsigned)(esp_timer_get_time() / 1000);
    atomic_compare_exchange_strong(&transcript_started_ms, &pending, now_ms);
    atomic_store(&last_retry_speech, saycraft_pick_language(text, RETRY_SPEECH,
        "我没听清。请按住电源键，再说一次。", "聞き取れませんでした。電源ボタンを押したまま、もう一度話してください。"));
    atomic_store(&app_repair_speech, saycraft_pick_language(text, APP_REPAIR_SPEECH,
        "这个玩法有点复杂，我再试一次。", "少し複雑なアプリですね。もう一度試します。"));
    atomic_store(&app_failure_speech, saycraft_pick_language(text, APP_FAILURE_SPEECH,
        "这个玩法有点复杂。您可以到 sugarat.ai 下载开发 Skill，或去玩法社区找找类似玩法。",
        "少し複雑なアプリです。sugarat.ai で開発スキルを入手するか、コミュニティで似た作品を探してみてください。"));
    atomic_store(&app_ready_speech, saycraft_pick_language(text, APP_READY_SPEECH,
        "应用做好了，已经帮你打开。", "アプリができました。すぐ使えます。"));
    atomic_store(&cover_ready_speech, saycraft_pick_language(text, COVER_READY_SPEECH,
        "图片做好了，现在全屏显示。", "イメージが完成しました。いっぱいに表示しています。"));
}

static void reset_captions(void)
{
    atomic_store(&transcript_started_ms, 0);
    xQueueReset(transcript_updates);
    xQueueReset(speech_updates);
    transcript_caption = (caption_t){0};
    speech_caption = (caption_t){0};
}

static uint32_t callback_generation(const void *user)
{
    return user ? *(const uint32_t *)user : atomic_load(&voice_generation);
}

static void queue_voice(voice_job_kind_t kind, const char *text, uint32_t generation)
{
    if (generation != atomic_load(&voice_generation)) return;
    voice_job_t job = { .kind = kind, .generation = generation };
    snprintf(job.text, sizeof(job.text), "%s", text);
    xQueueSend(voice_jobs, &job, portMAX_DELAY);
}

static void worker_speech(const char *text, void *user)
{
    const uint32_t generation = callback_generation(user);
    if (generation != atomic_load(&voice_generation)) return;
    atomic_store(&progress_turn, 0);
    queue_voice(text[0] ? VOICE_TEXT : VOICE_FINISH, text, generation);
}

static void worker_acknowledge(const char *text, void *user)
{
    queue_voice(VOICE_ACK, text, callback_generation(user));
}

typedef struct {
    uint32_t generation;
    bool started;
    const voice_job_t *progress;
#ifdef SAYCRAFT_VOICE_BENCH
    bool progress_fed;
#endif
} voice_output_t;

static bool progress_job_current(const voice_job_t *job);

static bool voice_output_canceled(void *context)
{
    const voice_output_t *output = context;
    return output->generation != atomic_load(&voice_generation) ||
           (output->progress && !progress_job_current(output->progress));
}

static esp_err_t play_voice_block(const int16_t *samples, size_t count, void *context)
{
    voice_output_t *output = context;
    if (!output->started) {
        xSemaphoreTake(voice_audio_lock, portMAX_DELAY);
        const sugarat_audio_stream_config_t config = { .playback_buffer_ms = 2500 };
        const esp_err_t err = voice_output_canceled(output) ? ESP_ERR_INVALID_STATE
            : sugarat_audio_stream_start(&config);
        output->started = err == ESP_OK;
        xSemaphoreGive(voice_audio_lock);
        if (err != ESP_OK) return err;
#ifdef SAYCRAFT_VOICE_BENCH
        ESP_LOGI("saycraft", "Voice output started");
#endif
    }
    const int64_t deadline = esp_timer_get_time() + 2500000;
    while (count) {
        if (voice_output_canceled(output)) return ESP_ERR_INVALID_STATE;
        const size_t queued = sugarat_audio_stream_write(samples, count);
        if (!queued) {
            if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
            vTaskDelay(1);
            continue;
        }
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
        if (output->progress && !output->progress_fed) {
            output->progress_fed = true;
            ESP_LOGI("saycraft", "progress PCM: kind=%d voice=%s phrase=%s", output->progress->progress,
                     VOICES[atomic_load(&selected_voice)].id, PROGRESS_PHRASES[output->progress->phrase]);
        }
#endif
        samples += queued;
        count -= queued;
    }
    return ESP_OK;
}

static bool finish_voice(voice_output_t *output)
{
    if (!output->started) return false;
    bool drained = false;
    const int64_t deadline = esp_timer_get_time() + 3500000;
    sugarat_audio_status_t status;
    while (!voice_output_canceled(output) && esp_timer_get_time() < deadline) {
        if (sugarat_audio_get_status(&status) && !sugarat_audio_stream_queued() && !status.out_active) {
            drained = true;
            break;
        }
        vTaskDelay(1);
    }
    xSemaphoreTake(voice_audio_lock, portMAX_DELAY);
    if (!voice_output_canceled(output)) sugarat_audio_stop();
    xSemaphoreGive(voice_audio_lock);
    const int64_t idle_deadline = esp_timer_get_time() + 800000;
    while (!voice_output_canceled(output) && esp_timer_get_time() < idle_deadline) {
        sugarat_audio_get_status(&status);
        if (status.state == SUGARAT_AUDIO_STATE_IDLE) return drained;
        vTaskDelay(1);
    }
    return false;
}

enum { ACK_CACHE_SAMPLES = 40000 };

typedef struct {
    int16_t *samples;
    size_t used, capacity;
    uint32_t generation;
} ack_cache_t;

static esp_err_t cache_ack(const int16_t *samples, size_t count, void *context)
{
    ack_cache_t *cache = context;
    if (count > cache->capacity - cache->used) return ESP_ERR_INVALID_SIZE;
    memcpy(cache->samples + cache->used, samples, count * sizeof(*samples));
    cache->used += count;
    return ESP_OK;
}

static const char *current_voice_id(void)
{
    return VOICES[atomic_load(&selected_voice)].id;
}

static bool voice_cache_canceled(void *context)
{
    const ack_cache_t *cache = context;
    return cache->generation != atomic_load(&voice_generation);
}

static esp_err_t prepare_voice_cache(ack_cache_t *cache, uint32_t generation)
{
    cache->generation = generation;
    cache->capacity = ACK_CACHE_SAMPLES;
    cache->samples = psram_alloc(cache->capacity * sizeof(*cache->samples));
    if (!cache->samples) return ESP_ERR_NO_MEM;
    saycraft_speech_t *speech;
    esp_err_t err = saycraft_speech_open(&speech, current_voice_id(), voice_cache_canceled, cache_ack, cache);
    if (err == ESP_OK) err = saycraft_speech_send(speech, SAYCRAFT_TASK_ACK);
    if (err == ESP_OK) err = saycraft_speech_finish(speech);
    saycraft_speech_close(speech);
    if (err == ESP_OK && !cache->used) err = ESP_ERR_INVALID_RESPONSE;
    if (err != ESP_OK) {
        free(cache->samples);
        *cache = (ack_cache_t){ 0 };
    }
    return err;
}

static void speak_ack(const char *text, const ack_cache_t *cache, saycraft_speech_t **speech, voice_output_t *output)
{
    const unsigned received_ms = atomic_load(&transcript_started_ms);
    const unsigned elapsed_ms = (unsigned)(esp_timer_get_time() / 1000) - received_ms;
    if (received_ms && elapsed_ms < ACK_TRANSCRIPT_LEAD_MS)
        vTaskDelay(pdMS_TO_TICKS(ACK_TRANSCRIPT_LEAD_MS - elapsed_ms) + 1);

    esp_err_t err = ESP_OK;
    if (cache->used && !strcmp(text, SAYCRAFT_TASK_ACK)) {
        err = play_voice_block(cache->samples, cache->used, output);
    } else {
        if (!*speech) err = saycraft_speech_open(speech, current_voice_id(), voice_output_canceled, play_voice_block, output);
        if (err == ESP_OK) err = saycraft_speech_send(*speech, text);
        /* Flush this short utterance while the model turn is still running. */
        if (err == ESP_OK) err = saycraft_speech_finish(*speech);
        saycraft_speech_close(*speech);
        *speech = NULL;
    }
    if (err != ESP_OK && !voice_output_canceled(output))
        ESP_LOGW("saycraft", "Short voice prompt failed: %s", esp_err_to_name(err));
}

static progress_kind_t current_progress_kind(void)
{
    switch (atomic_load(&turn_stage)) {
    case SAYCRAFT_MAKING_APP: return PROGRESS_APP;
    case SAYCRAFT_CREATING_IMAGE:
    case SAYCRAFT_OPENING_IMAGE: return PROGRESS_IMAGE;
#ifdef SAYCRAFT_JS_FIRMWARE
    case SAYCRAFT_SEARCHING_WEB:
#endif
    case SAYCRAFT_CHECKING_WEATHER: return PROGRESS_WEATHER;
    case SAYCRAFT_INPUT_FINISHED: return PROGRESS_THINK;
    default: return PROGRESS_INITIAL;
    }
}

static bool progress_job_current(const voice_job_t *job)
{
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    const progress_kind_t kind = current_progress_kind();
    const bool same_wait = job->progress == kind ||
                           (job->progress == PROGRESS_INITIAL && kind == PROGRESS_THINK);
    return (int32_t)(job->expires_ms - now_ms) > 0 &&
           job->generation == atomic_load(&voice_generation) &&
           job->turn == atomic_load(&progress_turn) && same_wait;
}

static void speak_progress(const voice_job_t *job, saycraft_speech_t **speech, voice_output_t *output)
{
    if (!progress_job_current(job)) return;
    const char *phrase = PROGRESS_PHRASES[job->phrase];
    output->progress = job;
#ifdef SAYCRAFT_VOICE_BENCH
    output->progress_fed = false;
#endif
    esp_err_t err = ESP_OK;
    if (!*speech) err = saycraft_speech_open(speech, current_voice_id(), voice_output_canceled,
                                           play_voice_block, output);
    if (err == ESP_OK) err = saycraft_speech_send(*speech, phrase);
    if (err == ESP_OK) err = saycraft_speech_finish(*speech);
    saycraft_speech_close(*speech);
    *speech = NULL;
    output->progress = NULL;
    if (!progress_job_current(job)) return;
    if (err != ESP_OK) {
        ESP_LOGW("saycraft", "Progress voice synthesis failed: %s", esp_err_to_name(err));
    } else {
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
        ESP_LOGI("saycraft", "progress spoken: kind=%d voice=%s phrase=%s",
                 job->progress, current_voice_id(), phrase);
#endif
        (void)saycraft_speech_open(speech, current_voice_id(), voice_output_canceled, play_voice_block, output);
    }
}

static void publish_voice_caption(const voice_job_t *job)
{
    const size_t used = append_caption(speech_text.text, strlen(speech_text.text), job->text);
    if (job->kind == VOICE_ACK) append_caption(speech_text.text, used, " ");
    xQueueOverwrite(speech_updates, &speech_text);
}

#ifdef SAYCRAFT_JS_FIRMWARE
static void cache_reminder(const voice_job_t *job, ack_cache_t *cache)
{
    atomic_store(&reminder_cached_id, 0);
    free(cache->samples);
    *cache = (ack_cache_t){ .generation = job->generation, .capacity = 80000 };
    cache->samples = psram_alloc(cache->capacity * sizeof(*cache->samples));
    if (!cache->samples) return;
    saycraft_speech_t *speech = NULL;
    esp_err_t err = saycraft_speech_open(&speech, current_voice_id(), voice_cache_canceled, cache_ack, cache);
    if (err == ESP_OK) err = saycraft_speech_send(speech, job->text);
    if (err == ESP_OK) err = saycraft_speech_finish(speech);
    saycraft_speech_close(speech);
    if (err == ESP_OK && cache->used) {
        atomic_store(&reminder_cached_id, job->turn);
        ESP_LOGI("saycraft", "Reminder voice cached id=%lu", (unsigned long)job->turn);
    } else {
        free(cache->samples);
        *cache = (ack_cache_t){0};
    }
}

static bool speak_reminder(const voice_job_t *job, const ack_cache_t *cache, voice_output_t *output)
{
    esp_err_t err;
    if (job->turn == atomic_load(&reminder_cached_id)) {
        err = play_voice_block(cache->samples, cache->used, output);
    } else {
        saycraft_speech_t *speech = NULL;
        err = saycraft_speech_open(&speech, current_voice_id(), voice_output_canceled, play_voice_block, output);
        if (err == ESP_OK) err = saycraft_speech_send(speech, job->text);
        if (err == ESP_OK) err = saycraft_speech_finish(speech);
        saycraft_speech_close(speech);
    }
    const bool drained = finish_voice(output);
    output->started = false;
    return err == ESP_OK && drained;
}
#endif

static void voice_worker(void *args)
{
    (void)args;
    bool sent = false;
    voice_output_t output = {0};
    ack_cache_t cache = {0};
#ifdef SAYCRAFT_JS_FIRMWARE
    ack_cache_t reminder_cache = {0};
#endif
    unsigned cache_voice = 0;
    saycraft_speech_t *speech = NULL;
    esp_err_t playback_error = ESP_OK;
    for (;;) {
        voice_job_t job;
        xQueueReceive(voice_jobs, &job, portMAX_DELAY);
        if (job.generation != atomic_load(&voice_generation)) continue;
        if (job.generation != output.generation) {
            saycraft_speech_close(speech);
            speech = NULL;
            output = (voice_output_t){.generation = job.generation};
            speech_text.text[0] = 0;
            sent = false;
            playback_error = ESP_OK;
        }
        const unsigned voice = atomic_load(&selected_voice);
        if (voice != cache_voice) {
            free(cache.samples);
            cache = (ack_cache_t){0};
            cache_voice = voice;
#ifdef SAYCRAFT_JS_FIRMWARE
            atomic_store(&reminder_cached_id, 0);
            free(reminder_cache.samples);
            reminder_cache = (ack_cache_t){0};
#endif
        }
        switch (job.kind) {
#ifdef SAYCRAFT_JS_FIRMWARE
            case VOICE_PREPARE_REMINDER:
                if (!atomic_load(&voice_busy)) cache_reminder(&job, &reminder_cache);
                break;
            case VOICE_REMINDER: {
                saycraft_speech_close(speech);
                speech = NULL;
                const bool delivered = speak_reminder(&job, &reminder_cache, &output);
                xSemaphoreTake(voice_audio_lock, portMAX_DELAY);
                if (!voice_output_canceled(&output)) {
                    atomic_store(&reminder_voice_result, delivered ? 1 : -1);
                    atomic_store(&voice_busy, false);
                }
                xSemaphoreGive(voice_audio_lock);
                break;
            }
#endif
            case VOICE_STOP:
                break;
            case VOICE_WARM_ACK:
                if (!atomic_load(&voice_busy) && !cache.used) (void)prepare_voice_cache(&cache, job.generation);
                break;
            case VOICE_PROGRESS: {
                speak_progress(&job, &speech, &output);
                unsigned pending = job.generation;
                atomic_compare_exchange_strong(&progress_pending, &pending, 0);
                break;
            }
            case VOICE_PRECONNECT:
                if (!speech && playback_error == ESP_OK)
                    (void)saycraft_speech_open(&speech, current_voice_id(), voice_output_canceled,
                                               play_voice_block, &output);
                break;
            case VOICE_ACK:
                publish_voice_caption(&job);
                speak_ack(job.text, &cache, &speech, &output);
                break;
            case VOICE_TEXT:
                if (playback_error != ESP_OK) break;
                publish_voice_caption(&job);
                if (!speech) playback_error = saycraft_speech_open(&speech, current_voice_id(),
                    voice_output_canceled, play_voice_block, &output);
                if (playback_error == ESP_OK) playback_error = saycraft_speech_send(speech, job.text);
                sent = playback_error == ESP_OK;
                if (playback_error != ESP_OK) {
                    saycraft_speech_close(speech);
                    speech = NULL;
                }
                break;
            case VOICE_FINISH:
                if (speech && sent && playback_error == ESP_OK) playback_error = saycraft_speech_finish(speech);
                saycraft_speech_close(speech);
                speech = NULL;
                finish_voice(&output);
                xSemaphoreTake(voice_audio_lock, portMAX_DELAY);
                if (!voice_output_canceled(&output)) {
#ifdef SAYCRAFT_VOICE_BENCH
                    ESP_LOGI("saycraft", "voice finished: voice=%s audio=%d result=%s",
                             current_voice_id(), output.started, esp_err_to_name(playback_error));
#endif
                    if (playback_error != ESP_OK) {
                        atomic_store(&voice_error, playback_error);
                        ESP_LOGW("saycraft", "speech stream failed: %s", esp_err_to_name(playback_error));
                    }
                    atomic_store(&voice_busy, false);
                }
                xSemaphoreGive(voice_audio_lock);
                speech_text.text[0] = 0;
                output.started = sent = false;
                playback_error = ESP_OK;
                break;
        }
    }
}

static void stop_voice(void)
{
    xSemaphoreTake(voice_audio_lock, portMAX_DELAY);
    const bool stopped = atomic_exchange(&voice_busy, false);
#ifdef SAYCRAFT_JS_FIRMWARE
    reminder_voice_id = 0;
    atomic_store(&reminder_voice_result, 0);
#endif
    const uint32_t generation = atomic_fetch_add(&voice_generation, 1) + 1;
    atomic_store(&progress_turn, 0);
    atomic_store(&progress_pending, 0);
    atomic_store(&voice_error, ESP_OK);
    if (stopped) sugarat_audio_stop();
    xSemaphoreGive(voice_audio_lock);
    xQueueReset(voice_jobs);
    const voice_job_t job = {.kind = VOICE_STOP, .generation = generation};
    (void)xQueueSend(voice_jobs, &job, 0);
    reset_captions();
    welcome_until_us = 0;
    if (phase == PHASE_WORKING) {
        ignore_turn_result = true;
        phase = PHASE_IDLE;
    }
}

static void update_turn_stage(saycraft_turn_stage_t stage, void *user)
{
    const uint32_t generation = callback_generation(user);
    if (generation != atomic_load(&voice_generation)) return;
    if (stage != SAYCRAFT_OPENING_IMAGE && stage != atomic_load(&turn_stage))
        atomic_store(&stage_started_ms, (uint32_t)(esp_timer_get_time() / 1000));
    atomic_store(&turn_stage, stage);
    if (stage != SAYCRAFT_ENCODING) return;
    const voice_job_t job = { .kind = VOICE_PRECONNECT, .generation = generation };
    xQueueSend(voice_jobs, &job, portMAX_DELAY);
}

static bool worker_turn_canceled(void *user)
{
    return callback_generation(user) != atomic_load(&voice_generation);
}

static void run_worker(void *args)
{
    (void)args;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const bool repairing = worker_repairs_app;
        event_t event = {.turn = atomic_load(&worker_turn), .repaired = repairing};
        if (!repairing) worker_transcript_text[0] = 0;
        uint32_t generation = worker_voice_generation;
#ifdef SAYCRAFT_VOICE_BENCH
        const unsigned test_samples = atomic_load(&bench_count);
#endif
        if (turn_samples < MIN_SAMPLES) {
            memset(reply, 0, sizeof(*reply));
            reply->kind = SAYCRAFT_REPLY_NO_SPEECH;
        } else {
            saycraft_sink_t sink = {
                .turn_stage = update_turn_stage, .transcript = worker_transcript,
                .acknowledge = worker_acknowledge,
                .speech = worker_speech, .canceled = worker_turn_canceled, .user = &generation,
                .retry_transcript = repairing ? worker_transcript_text : NULL,
                .retry_diagnostic = repairing ? app_retry_diagnostic : NULL,
                .retry_source = repairing && app_retry_source[0] ? app_retry_source : NULL,
#ifdef SAYCRAFT_JS_FIRMWARE
                .current_bottle = have_scene && current_bottle,
#endif
            };
            event.err = saycraft_minimax_turn(turn_pcm, turn_samples, have_scene ? current_lua : NULL, reply, &sink);
        }
        if (generation == atomic_load(&voice_generation)) atomic_store(&progress_turn, 0);
        if (event.err == ESP_OK && reply->kind == SAYCRAFT_REPLY_NO_SPEECH) {
            ESP_LOGI("saycraft", "No speech recognized");
            worker_speech(atomic_load(&last_retry_speech), &generation);
        }
        ESP_LOGI("saycraft", "turn=%u result=%s stack_free_min=%u", (unsigned)event.turn,
                 esp_err_to_name(event.err), (unsigned)uxTaskGetStackHighWaterMark(NULL));
#ifdef SAYCRAFT_VOICE_BENCH
        if (test_samples) {
            if (event.err == ESP_OK && reply->kind == SAYCRAFT_REPLY_TEXT)
                ESP_LOGI("saycraft", "Test reply: %s", reply->text);
            atomic_store(&bench_count, 0);
            atomic_store(&bench_busy, false);
        }
#endif
        worker_speech("", &generation);
        xQueueSend(results, &event, portMAX_DELAY);
    }
}

static void audio_event(const sugarat_audio_event_t *event, void *data)
{
    (void)data;
    if (event->operation == SUGARAT_AUDIO_STATE_RECORDING ||
        event->operation == SUGARAT_AUDIO_STATE_PLAYING) xQueueOverwrite(audio_events, event);
}

static void stop_capture(void)
{
    if (capture != CAP_ACTIVE) return;
    capture = CAP_STOPPING;
    sugarat_audio_stop();
}

#ifdef SAYCRAFT_JS_FIRMWARE
static void stop_rain(void)
{
    if (!rain_playing) return;
    rain_playing = false;
    sugarat_audio_stop();
    ESP_LOGI("saycraft", "Rain ambience stopped");
}

static void update_rain(int64_t now)
{
    static js_rain_t rain;
    static int64_t retry_us;
    if (!on_app || on_cover || !have_scene || !scene_wants_rain() || scene_wants_mic_level() ||
        input_blocked() || sdgoods_cc_is_open() || phase != PHASE_IDLE || capture != CAP_FREE ||
        app_audio != APP_AUDIO_IDLE || reminder_waiting_audio || completion_pending ||
        atomic_load(&voice_busy)) {
        stop_rain();
        return;
    }
    if (!rain_playing) {
        sugarat_audio_status_t status;
        if (now < retry_us || !sugarat_audio_get_status(&status) || status.state != SUGARAT_AUDIO_STATE_IDLE) return;
        retry_us = now + 1000000;
        const sugarat_audio_stream_config_t config = {.playback_buffer_ms = 2500};
        const esp_err_t err = sugarat_audio_stream_start(&config);
        if (err != ESP_OK) {
            ESP_LOGW("saycraft", "Rain ambience unavailable: %s", esp_err_to_name(err));
            return;
        }
        rain_playing = true;
        ESP_LOGI("saycraft", "Rain ambience started");
    }
    if (sugarat_audio_stream_queued() < 3500) {
        int16_t samples[512];
        js_rain_render(&rain, samples, sizeof(samples) / sizeof(samples[0]));
        (void)sugarat_audio_stream_write(samples, sizeof(samples) / sizeof(samples[0]));
    }
}

static void stop_app_mic_level(void)
{
    scene_set_mic_level(NULL);
    app_mic_attempted = false;
    if (!app_mic_monitoring) return;
    app_mic_monitoring = false;
    sugarat_audio_stop();
}

static void update_app_mic_level(void)
{
    if (phase != PHASE_IDLE || capture != CAP_FREE || app_audio != APP_AUDIO_IDLE ||
        !on_app || on_cover || input_blocked() || atomic_load(&voice_busy) || !scene_wants_mic_level() ||
        reminder_waiting_audio) {
        stop_app_mic_level();
        return;
    }

    sugarat_audio_status_t audio;
    sugarat_audio_get_status(&audio);
    if (!app_mic_attempted && audio.state == SUGARAT_AUDIO_STATE_IDLE) {
        app_mic_attempted = true;
        const esp_err_t err = sugarat_audio_monitor();
        app_mic_monitoring = err == ESP_OK;
        if (err != ESP_OK) ESP_LOGW("saycraft", "App microphone monitor failed: %s", esp_err_to_name(err));
    }
    const bool live = app_mic_monitoring && audio.state == SUGARAT_AUDIO_STATE_MONITORING && audio.level_valid;
    scene_set_mic_level(live ? &audio.level_dbfs : NULL);
}
#endif

static void abandon_app_audio(void)
{
#ifdef SAYCRAFT_JS_FIRMWARE
    stop_rain();
    stop_app_mic_level();
#endif
    scene_take_recorder_action();
    app_clip_samples = 0;
    app_audio_error = false;
    app_audio_abandon = app_audio == APP_AUDIO_RECORD || app_audio == APP_AUDIO_PLAY;
    if (app_audio_abandon) app_audio_stop = true;
    scene_set_recorder_status("idle", 0);
}

void sdgoods_app_pre_poweroff(void)
{
    stop_capture();
    abandon_app_audio();
#ifdef SAYCRAFT_JS_FIRMWARE
    scene_pause_motion();
#endif
    saycraft_cover_panel_close();
}

/* ---- surfaces --------------------------------------------------------------------------------- */

static void show_conv(void)
{
#ifdef SAYCRAFT_JS_FIRMWARE
    if (on_app) sdgoods_lvgl_fast_loop(false);
    active_us = esp_timer_get_time();
#endif
    if (cover_panel) close_cover_panel(NULL);
    if (on_app) {
#ifdef SAYCRAFT_JS_FIRMWARE
        js_sound_t discarded;
        scene_take_sound(&discarded);
        scene_pause_motion();
#else
        scene_sound_t discarded;
        scene_take_sound(&discarded);
#endif
        scene_take_panel();
        abandon_app_audio();
    }
    on_app = false;
    on_cover = false;
    listening = false;
    completion_pending = COMPLETION_NONE;
    lv_scr_load(conv);
    sdgoods_app_shell_bind(conv);
    last_frame_us = 0;
    next_frame_us = 0;
}

static void show_app(void)
{
    on_app = true;
    on_cover = false;
    listening = false;
    lv_scr_load(app);
    sdgoods_app_shell_bind(app);
#ifdef SAYCRAFT_JS_FIRMWARE
    active_us = esp_timer_get_time();
    sdgoods_lvgl_fast_loop(scene_has_3d());
#endif
}

static void show_cover(uint16_t *pixels)
{
    if (!cover_screen) {
        cover_screen = lv_obj_create(NULL);
        lv_obj_clear_flag(cover_screen, LV_OBJ_FLAG_SCROLLABLE);
        cover_image = lv_img_create(cover_screen);
        lv_obj_center(cover_image);
    }
    lv_img_cache_invalidate_src(&cover_dsc);
    free(cover_pixels);
    cover_pixels = pixels;
    cover_dsc = (lv_img_dsc_t){
        .header = { .cf = LV_IMG_CF_TRUE_COLOR, .w = 360, .h = 360 },
        .data_size = 360 * 360 * sizeof(*cover_pixels),
        .data = (const uint8_t *)cover_pixels,
    };
    lv_img_set_src(cover_image, &cover_dsc);
    on_app = true;
    on_cover = true;
    listening = false;
    dwell_until_us = 0;
    lv_scr_load(cover_screen);
    sdgoods_app_shell_bind(cover_screen);
#ifdef SAYCRAFT_JS_FIRMWARE
    active_us = esp_timer_get_time();
    sdgoods_lvgl_fast_loop(false);
#endif
    ESP_LOGI("saycraft", "Full-screen cover displayed");
}

static void close_cover_panel(lv_event_t *event)
{
    (void)event;
    lv_obj_t *screen = cover_panel;
    cover_panel = NULL;
    saycraft_cover_panel_close();
    lv_obj_t *back = on_cover ? cover_screen : on_app ? app : conv;
    lv_scr_load(back);
    sdgoods_app_shell_bind(back);
    if (screen) lv_obj_del_async(screen);
}

static bool install_scene(const char *source, const char **failure)
{
#ifdef SAYCRAFT_JS_FIRMWARE
    if (!scene_start_for_request(canvas, source, reply->bottle_allowed, reply->flight_first_tap, failure)) return false;
    current_bottle = scene_has_bottle();
#else
    if (failure) *failure = NULL;
    if (!scene_start(canvas, source)) return false;
#endif
    abandon_app_audio();
    snprintf(current_lua, SAYCRAFT_SCRIPT_MAX, "%s", source);
    have_scene = true;
    scene_elapsed_ms = 0; /* a new app starts its own clock */
    ESP_LOGI("saycraft", "App passed first-frame validation");
    return true;
}

/* ---- key -------------------------------------------------------------------------------------- */

static bool input_blocked(void)
{
    return network != NULL || cover_panel != NULL ||
           sdgoods_power_is_suspended() || sdgoods_app_shell_menu_is_open();
}

static void preconnect_voice(void)
{
    const voice_job_t job = {.kind = VOICE_PRECONNECT, .generation = atomic_load(&voice_generation)};
    (void)xQueueSend(voice_jobs, &job, 0);
}

static void start_capture(void)
{
    if (phase == PHASE_LISTENING || capture != CAP_FREE || app_audio != APP_AUDIO_IDLE || send_pending) return;
    interrupted_press = false;
    sugarat_wifi_snapshot_t state;
    sugarat_wifi_snapshot(wifi, &state);
    if (state.phase != SW_CONNECTED) {
        notice = "Connect to Wi-Fi";
        return;
    }
    preview_voice = false;
    app_retry_pending = app_failure_pending = false;
    requested_voice = atomic_load(&selected_voice);
    interrupted_press = phase == PHASE_WORKING || atomic_load(&voice_busy);
    stop_voice();
    retry_pending = false;
    if (interrupted_press) {
        dwell_until_us = 0;
        completion_pending = COMPLETION_NONE;
#ifdef SAYCRAFT_VOICE_BENCH
        ESP_LOGI("saycraft", "Power press interrupted voice");
#endif
    }
#ifdef SAYCRAFT_JS_FIRMWARE
    stop_rain();
    stop_app_mic_level();
#endif
    if (sugarat_audio_record(RECORD_MS) != ESP_OK) {
        notice = "Mic unavailable";
        return;
    }
    notice = NULL;
    send_pending = false;
    recording_ready = false;
    listening = !on_app;
    capture = CAP_ACTIVE;
    phase = PHASE_LISTENING;
    if (!on_app) preconnect_voice();
#ifdef SAYCRAFT_VOICE_BENCH
    ESP_LOGI("saycraft", "Power capture started");
#endif
}

static void discard_capture(void)
{
    retry_pending = false;
    send_pending = false;
    recording_ready = false;
    listening = false;
    completion_pending = COMPLETION_NONE;
    if (phase == PHASE_LISTENING) phase = PHASE_IDLE;
    stop_capture();
}

static void interrupt_app(void)
{
    scene_take_panel();
    discard_capture();
    abandon_app_audio();
}

static bool queue_progress_voice(unsigned phrase, int64_t expires_us)
{
    const uint32_t generation = atomic_load(&voice_generation);
    unsigned pending = 0;
    if (!atomic_compare_exchange_strong(&progress_pending, &pending, generation)) return false;
    const voice_job_t job = {
        .kind = VOICE_PROGRESS, .turn = turn_id, .generation = generation,
        .progress = progress_kind, .expires_ms = (uint32_t)(expires_us / 1000), .phrase = phrase,
    };
    if (xQueueSend(voice_jobs, &job, 0) == pdPASS) return true;
    atomic_store(&progress_pending, 0);
    return false;
}

static void update_progress_voice(int64_t now)
{
    if (phase != PHASE_WORKING || !atomic_load(&progress_turn)) return;

    const progress_kind_t kind = current_progress_kind();
    if (kind == PROGRESS_INITIAL) return;
    const int64_t interval = kind == PROGRESS_THINK ? THINK_PROMPT_US : CREATION_PROMPT_US;
    if (kind != progress_kind) {
        progress_kind = kind;
        next_progress_us = now + interval;
    }
    if (now < next_progress_us) return;

    const unsigned choices = PROGRESS_PHRASE_COUNT - 1 - (last_progress_phrase != 0);
    unsigned phrase = 1 + esp_random() % choices;
    if (last_progress_phrase && phrase >= last_progress_phrase) phrase++;
    if (!queue_progress_voice(phrase, now + interval)) return;
    last_progress_phrase = phrase;
    next_progress_us = now + interval;
}

static void dispatch_turn(void)
{
    if (turn_in_flight || !recording_ready) return;
    size_t count = 0;
    const int16_t *pcm = sugarat_audio_get_recording(&count);
#ifdef SAYCRAFT_VOICE_BENCH
    const unsigned test_samples = atomic_load(&bench_count);
    if (test_samples) {
        pcm = bench_pcm;
        count = test_samples;
    }
#endif
    turn_samples = pcm ? count : 0;
    if (turn_samples) memcpy(turn_pcm, pcm, turn_samples * sizeof(*turn_pcm));
    turn_in_flight = true;
    ignore_turn_result = false;
    send_pending = false;
    worker_voice_generation = atomic_load(&voice_generation);
    worker_repairs_app = false;
    atomic_store(&voice_busy, true);
    atomic_store(&voice_error, ESP_OK);
    recording_ready = false;
    completion_pending = COMPLETION_NONE;
    reset_captions();
    atomic_store(&turn_stage, SAYCRAFT_ENCODING);
    turn_id++;
    atomic_store(&worker_turn, turn_id);
    phase = PHASE_WORKING;
    progress_kind = PROGRESS_INITIAL;
    last_progress_phrase = 0;
    atomic_store(&progress_turn, turn_id);
    next_progress_us = esp_timer_get_time() + THINK_PROMPT_US;
    (void)queue_progress_voice(0, next_progress_us);
    xTaskNotifyGive(worker);
}

static void handle_key(bool down, bool blocked)
{
    const int64_t now_us = esp_timer_get_time();
    const uint32_t now_ms = (uint32_t)(now_us / 1000);
#ifdef SAYCRAFT_JS_FIRMWARE
    if (down) active_us = now_us;
#endif
    const saycraft_key_event_t event = saycraft_key_step(&key, down, now_ms, on_app, blocked);
    const saycraft_plan_t plan =
        saycraft_plan(event, on_app, capture == CAP_ACTIVE && phase == PHASE_LISTENING, recording_ready);
    if (plan.start_capture) start_capture();
    if (plan.discard) {
        discard_capture();
        stop_voice();
        retry_pending = plan.prompt_repeat && !interrupted_press;
        interrupted_press = false;
    }
    if (plan.send) {
#ifdef SAYCRAFT_VOICE_BENCH
        ESP_LOGI("saycraft", "Power capture released to send");
#endif
        released_us = esp_timer_get_time();
        speech_timed = false;
        listening = false;
        send_pending = true;
        interrupted_press = false;
        if (recording_ready) dispatch_turn();
        else stop_capture();
    }
    if (plan.back_to_conv && on_app) show_conv();
}

/*
 * A speech press belongs to Saycraft through its debounced release, even if a system panel
 * interrupts the recording. The platform handles new presses that start on a system panel.
 */
void __wrap_sdgoods_power_key_poll(void)
{
    const bool blocked = input_blocked();
    if (blocked && !key.raw_down && !key.stable_down) {
#ifdef SAYCRAFT_JS_FIRMWARE
        if (sdgoods_power_is_suspended()) active_us = esp_timer_get_time();
#endif
        saycraft_key_reset(&key);
        __real_sdgoods_power_key_poll();
        return;
    }
    bool down = gpio_get_level(BOARD_KEY_GPIO) == BOARD_KEY_ACTIVE_LEVEL;
#ifdef SAYCRAFT_VOICE_BENCH
    down = down || esp_timer_get_time() < bench_key_until_us;
#endif
    handle_key(down, blocked);
}

/* ---- orb -------------------------------------------------------------------------------------- */

static float voice_level(uint8_t percent, float floor, float span)
{
    return fminf(1.0f, fmaxf(0.0f, ((float)percent - floor) / span));
}

static void receive_caption(QueueHandle_t queue, caption_t *caption, int64_t now, int64_t dwell)
{
    if (xQueueReceive(queue, &caption->latest, 0) == pdPASS) caption->expires_us = now + dwell;
}

static bool reveal_caption(caption_t *caption, int64_t now)
{
    const size_t end = saycraft_typewriter_step(&caption->writer, caption->latest.text, now);
    if (!end) return false;
    size_t start = end > sizeof(caption->line) - 1 ? end - sizeof(caption->line) + 1 : 0;
    while (((unsigned char)caption->latest.text[start] & 0xc0) == 0x80) start++;
    memcpy(caption->line, caption->latest.text + start, end - start);
    caption->line[end - start] = 0;
    while (lv_txt_get_width(caption->line, strlen(caption->line), &saycraft_caption_font,
                            0, LV_TEXT_FLAG_NONE) >= ARC_SOURCE_W) {
        uint32_t next = 0;
        _lv_txt_encoded_next(caption->line, &next);
        memmove(caption->line, caption->line + next, strlen(caption->line + next) + 1);
    }
    return true;
}

static void update_status_arc(const char *label, bool animated, const lv_font_t *font,
                              bool updated, bool immediate, float dt, int64_t now)
{
    if ((label != arc_label && (immediate || arc_opacity == 0)) || (label == arc_label && updated)) {
        arc_label = label;
        arc_has_mask = label && build_status_arc(label, animated, font, false);
    }
    const bool visible = arc_has_mask && arc_label == label &&
                         (arc_opacity > 0 || orb_at_size(orb, LISTENING_RADIUS));
    arc_opacity = fmaxf(0.0f, fminf(255.0f, arc_opacity + (visible ? dt : -dt) * 1100.0f));
    const size_t phase = (now / 240000) % ARC_PHASES;
    if (arc_opacity > 0 && status_arc) {
        const orb_overlay_t arc = {
            .x = ARC_X, .y = ARC_Y, .w = ARC_W, .h = ARC_H, .opa = (uint8_t)arc_opacity,
            .mask = status_arc + phase * ARC_W * ARC_H,
        };
        orb_set_status(orb, &arc);
    } else {
        orb_set_status(orb, NULL);
    }
}

static void render_orb_strips(int first, int end)
{
    /* Current and previous coverage are needed when the orb shrinks at the start of recording. */
    for (int y = first; y < end; y += ORB_STRIP_ROWS) {
        const int bottom = y + ORB_STRIP_ROWS < end ? y + ORB_STRIP_ROWS : end;
        lv_area_t dirty = { .x1 = ORB_SIZE, .y1 = bottom, .x2 = -1, .y2 = -1 };
        for (int row = y; row < bottom; row += 2) {
            int left = 0;
            int right = ORB_SIZE;
            if (!orb_clip_strip(orb, row, 2, &left, &right)) continue;
            orb_fill_rows_paired_stride(orb, framebuffer + row * ORB_SIZE + left,
                                        left, row, right, 2, ORB_SIZE);
            if (left < dirty.x1) dirty.x1 = left;
            if (right - 1 > dirty.x2) dirty.x2 = right - 1;
            if (row < dirty.y1) dirty.y1 = row;
            dirty.y2 = row + 1;
        }
        if (dirty.y1 <= dirty.y2) lv_obj_invalidate_area(orb_image, &dirty);
    }
}

static const char *idle_label(saycraft_idle_message_t message)
{
    switch (message) {
    case SAYCRAFT_IDLE_WELCOME: return "Hi, I'm Saycraft";
    case SAYCRAFT_IDLE_TALK: return SDG_T("长按电源键跟我说话", POWER_TIP_EN);
    case SAYCRAFT_IDLE_TIMER: return SDG_T("试试做个番茄钟", "Try a focus timer");
    case SAYCRAFT_IDLE_MAZE: return SDG_T("试试做个倾斜迷宫", "Try a tilt maze");
    case SAYCRAFT_IDLE_BATTERY: return SDG_T("可以问我还剩多少电", "Ask my battery level");
    case SAYCRAFT_IDLE_NONE: return NULL;
    }
    return NULL;
}

static void update_voice_name(int64_t now)
{
    if (!voice_name_started_us) return;
    const int64_t elapsed = now - voice_name_started_us;
    const int64_t hold_end = VOICE_NAME_FADE_IN_US + VOICE_NAME_HOLD_US;
    const int64_t end = hold_end + VOICE_NAME_FADE_OUT_US;
    if (elapsed >= end) {
        voice_name_started_us = 0;
        lv_obj_add_flag(voice_name_label, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    float fraction = 1;
    if (elapsed < VOICE_NAME_FADE_IN_US)
        fraction = (float)elapsed / VOICE_NAME_FADE_IN_US;
    else if (elapsed > hold_end)
        fraction = (float)(end - elapsed) / VOICE_NAME_FADE_OUT_US;
    const lv_opa_t opacity = (lv_opa_t)(LV_OPA_COVER * fraction*fraction*(3 - 2*fraction));
    if (lv_obj_get_style_opa(voice_name_label, 0) != opacity)
        lv_obj_set_style_opa(voice_name_label, opacity, 0);
}

#ifdef SAYCRAFT_JS_FIRMWARE
static bool standby_has_dial(void)
{
    return reminder_clock.count || (reminder_shown && reminder_hide_us);
}

static void draw_standby_orb(int64_t now)
{
    static char previous_title[SAYCRAFT_REMINDER_TITLE_BYTES];
    static int previous_minute;
    static bool lower_mask;
    const bool dial = standby_has_dial();
    const float target = dial ? 0.38f : LISTENING_RADIUS;
    const int lower_y = ORB_SIZE - ARC_Y - ARC_H;
    const bool alert = reminder_shown && reminder_hide_us;
    const bool pending = reminder_clock.next.id != 0;
    const char *title = alert ? lv_label_get_text(reminder_label) : pending ? reminder_clock.next.title : "";
    const int minute = !alert && pending ? reminder_clock.next_minute : -1;
    const bool caption_changed = arc_label || previous_minute != minute || strcmp(previous_title, title);
    const bool at_size = orb_at_size(orb, target);
    const bool advance = now >= next_frame_us && (!standby_static || !at_size || !next_frame_us);
    if (caption_changed) {
        char label[72];
        if (minute >= 0) snprintf(label, sizeof(label), "%02d:%02d  %s", minute / 60, minute % 60, title);
        else snprintf(label, sizeof(label), "%s", title);
        while (lv_txt_get_width(label, strlen(label), &saycraft_caption_font,
                                0, LV_TEXT_FLAG_NONE) >= ARC_SOURCE_W - 12) {
            size_t end = strlen(label) - 1;
            while (end && ((unsigned char)label[end] & 0xc0) == 0x80) end--;
            label[end] = 0;
        }
        arc_label = NULL;
        arc_has_mask = false;
        arc_opacity = 0;
        previous_minute = minute;
        snprintf(previous_title, sizeof(previous_title), "%s", title);
        lower_mask = label[0] && build_status_arc(label, false, &saycraft_caption_font, true);
    }
    if (caption_changed || advance) {
        if (lower_mask) {
            const orb_overlay_t arc = {
                .x = ARC_X, .y = lower_y, .w = ARC_W, .h = ARC_H,
                .opa = 255, .mask = status_arc,
            };
            orb_set_status(orb, &arc);
        } else {
            orb_set_status(orb, NULL);
        }
    }
    if (advance) {
        const float dt = last_frame_us ? (float)(now - last_frame_us) / 1e6f : 0.033f;
        last_frame_us = now;
        next_frame_us = now + (at_size ? 125000 : 40000);
        orb_set_idle_look(orb, false);
        orb_set_size(orb, target, 0);
        orb_set_tint(orb, 0x70cbb3, 0.8f);
        if (active_cpu) (void)esp_pm_lock_acquire(active_cpu);
        orb_update(orb, dt, ORB_IDLE, 0);
        orb_prepare(orb);
        render_orb_strips(0, ORB_SIZE);
        if (active_cpu) (void)esp_pm_lock_release(active_cpu);
    } else if (caption_changed) {
        render_orb_strips(lower_y, lower_y + ARC_H);
    }
    saycraft_standby_update(true, dial, !standby_static, &reminder_clock,
                            (int)(orb_radius(orb) * ORB_SIZE / 2), now);
}
#endif

static void draw_orb(void)
{
    if (on_app || input_blocked()) return;
    const int64_t now = esp_timer_get_time();
    update_voice_name(now);
    bool active = listening;
    bool reference = false;
    float level = 0;
#ifdef SAYCRAFT_ORB_BENCH
    const bool benchmarking = orb_bench_step(now, &reference, &active);
    if (benchmarking && active) level = 0.45f;
    if (orb) orb_set_aperture(orb, reference && active ? 1.0f : 0.0f);
#else
    const bool benchmarking = false;
#endif
    if (!orb) return;
#ifdef SAYCRAFT_JS_FIRMWARE
    if (display_power == DISPLAY_STANDBY && !benchmarking) {
        draw_standby_orb(now);
        return;
    }
#endif
    const int interval = reference ? 50000 : FRAME_INTERVAL_US;
    if (last_frame_us && now < next_frame_us) return;
    const bool connecting = wifi_restoring && !benchmarking;
    if (connecting && !last_frame_us) orb_start_at_size(orb, LISTENING_RADIUS);
    const float dt = last_frame_us ? (float)(now - last_frame_us) / 1e6f : 1.0f / 30.0f;
    last_frame_us = now;
    if (reference || next_frame_us < now - interval) next_frame_us = now + interval;
    else next_frame_us += interval;

    sugarat_audio_status_t audio = { 0 };
    if (!benchmarking) (void)sugarat_audio_get_status(&audio);
    const saycraft_turn_stage_t stage = atomic_load(&turn_stage);
    const bool making_app = !benchmarking && phase == PHASE_WORKING && stage == SAYCRAFT_MAKING_APP;
    const bool speaking = !benchmarking && !making_app && atomic_load(&voice_busy) && audio.out_active;
    const bool making_image = !benchmarking && phase == PHASE_WORKING &&
                              (stage == SAYCRAFT_CREATING_IMAGE || stage == SAYCRAFT_OPENING_IMAGE);
    static char elapsed_label[32];
    bool elapsed_changed = false;
    orb_mode_t mode = ORB_IDLE;
    if (active) {
        mode = ORB_LISTEN;
        if (!benchmarking) level = voice_level(audio.peak_percent, 28, 37);
    } else if (speaking) {
        mode = ORB_SPEAK;
        level = voice_level(audio.out_level_percent, 18, 40);
    } else if (phase == PHASE_WORKING || send_pending || dwell_until_us || atomic_load(&voice_busy)) {
        mode = ORB_THINK;
    }
    const bool quiet = phase == PHASE_IDLE && !send_pending && !atomic_load(&voice_busy);
    const char *label = NULL;
    uint32_t tint = making_app ? 0x70cbb3 : 0x52e9d2;
    if (connecting) {
        label = "Connecting to Wi-Fi";
        tint = 0x669fe5;
    } else if (!benchmarking && !speaking && phase == PHASE_WORKING) {
        switch (stage) {
        case SAYCRAFT_ENCODING:
            label = "One moment";
            tint = 0xe6b66d;
            break;
        case SAYCRAFT_RECOGNIZING:
            tint = 0xb799eb;
            break;
        case SAYCRAFT_INPUT_FINISHED:
            label = "Thinking";
            tint = 0xb799eb;
            break;
        case SAYCRAFT_MAKING_APP:
            label = "Making it";
            break;
#ifdef SAYCRAFT_JS_FIRMWARE
        case SAYCRAFT_SEARCHING_WEB:
            label = "Searching web";
            break;
#endif
        case SAYCRAFT_CHECKING_WEATHER:
            label = "Checking forecast";
            break;
        case SAYCRAFT_CREATING_IMAGE:
            label = "Creating image";
            tint = 0x84bfff;
            break;
        case SAYCRAFT_OPENING_IMAGE:
            label = "Opening image";
            tint = 0x84bfff;
            break;
        }
        if (making_app || making_image) {
            const uint32_t started = atomic_load(&stage_started_ms);
            const int32_t elapsed = (uint32_t)(now / 1000) - started;
            char formatted[sizeof(elapsed_label)];
            snprintf(formatted, sizeof(formatted), "%s %lu%c", label,
                     (unsigned long)(elapsed > 0 ? elapsed / 1000 : 0), making_app ? 's' : 'S');
            elapsed_changed = strcmp(elapsed_label, formatted) != 0;
            if (elapsed_changed) strcpy(elapsed_label, formatted);
            label = elapsed_label;
        }
    } else if (!benchmarking && quiet && dwell_until_us && !notice) {
        label = "Opening app";
        tint = 0x70cbb3;
    } else if (!benchmarking && quiet && notice) {
        label = notice;
        tint = 0xe68b65;
    }
    caption_t *caption = NULL;
    if (!benchmarking && !active && !connecting && !notice) {
        receive_caption(transcript_updates, &transcript_caption, now, CAPTION_USER_US);
        receive_caption(speech_updates, &speech_caption, now, 0);
        if (making_app) {
            transcript_caption.expires_us = 0;
            speech_caption.latest.text[0] = 0;
        } else if (speaking && speech_caption.latest.text[0] &&
                   (audio.out_level_percent > 0 || speech_caption.writer.shown)) {
            transcript_caption.expires_us = 0;
            caption = &speech_caption;
            tint = 0x52e9d2;
        } else if (!speech_caption.writer.shown && now < transcript_caption.expires_us) {
            caption = &transcript_caption;
            tint = 0xb799eb;
        }
    }
    const char *idle_text = NULL;
    if (!benchmarking && !label && !caption && !active && phase == PHASE_IDLE && !sdgoods_cc_is_open()) {
        switch (idle_message) {
        case SAYCRAFT_IDLE_WELCOME:
        case SAYCRAFT_IDLE_NONE:
            if (now < welcome_until_us)
                idle_text = welcome_until_us - now > WELCOME_CARD_US / 2
                    ? idle_label(SAYCRAFT_IDLE_WELCOME) : POWER_TIP_EN;
            break;
        default:
            idle_text = idle_label(idle_message);
            break;
        }
        if (idle_text) {
            label = idle_text;
            tint = 0x70cbb3;
        }
    }
    bool updated = caption && reveal_caption(caption, now);
    if (caption && caption->line[0]) label = caption->line;
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
    const bool new_caption = caption && label == caption->line && arc_label != label;
#endif
    const bool awaiting_transcript = !benchmarking && phase == PHASE_WORKING && stage == SAYCRAFT_RECOGNIZING;
    const bool compact = (active && !reference) || awaiting_transcript || making_app || label || arc_opacity > 0;
    const bool idle_look = quiet && idle_text && idle_message >= SAYCRAFT_IDLE_TALK;
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
    static bool was_looking;
    if (idle_look != was_looking) {
        ESP_LOGI("saycraft", "Idle look %s", idle_look ? "started" : "ended");
        was_looking = idle_look;
    }
#endif
    orb_set_idle_look(orb, idle_look);
    orb_set_size(orb, compact ? LISTENING_RADIUS : ORB_PARAMS.radius,
                 compact && !making_app ? LISTENING_HEARTBEAT : 0.0f);
    orb_set_tint(orb, tint, compact ? 0.8f : 0.0f);
    const bool timed_label = label == elapsed_label;
    const bool animate_label = !making_app && !caption && !timed_label &&
                               (connecting || phase == PHASE_WORKING || dwell_until_us);
    update_status_arc(label, animate_label, caption || idle_text ? &saycraft_caption_font : &lv_font_montserrat_20,
                      updated || (timed_label && elapsed_changed),
                      making_app || caption != NULL || timed_label, dt, now);
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
    if (timed_label && elapsed_changed) ESP_LOGI("saycraft", "Progress: %s", label);
    if (new_caption && arc_has_mask && arc_opacity > 0 && released_us) {
        ESP_LOGI("saycraft", "%s_caption_ms=%lld",
                 caption == &transcript_caption ? "user" : "agent", (now - released_us) / 1000);
    }
#endif
    orb_update(orb, dt, mode, level);
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
    static int making_app_audio = -1;
    const int app_audio_state = making_app ? audio.out_active : -1;
    if (making_app && app_audio_state != making_app_audio)
        ESP_LOGI("saycraft", "App progress display: audio=%d compact=%d label=%s",
                 app_audio_state, orb_at_size(orb, LISTENING_RADIUS), label ? label : "");
    making_app_audio = app_audio_state;
#endif
    orb_prepare(orb);
#ifdef SAYCRAFT_ORB_BENCH
    if (reference) {
        orb_fill_reference(orb, framebuffer);
        lv_obj_invalidate(orb_image);
    } else
#endif
    {
        render_orb_strips(0, ORB_SIZE);
    }
#ifdef SAYCRAFT_ORB_BENCH
    orb_bench_rendered(esp_timer_get_time() - now);
#endif
    if (!reference) lv_refr_now(lv_disp_get_default());
}

/* ---- turn ------------------------------------------------------------------------------------- */

static const char *failure_text(esp_err_t err)
{
    switch (err) {
    case ESP_ERR_NOT_FOUND: return "No API key";
    case ESP_ERR_INVALID_RESPONSE: return "Please try again";
    case ESP_ERR_NO_MEM: return "Low memory";
    default: return "Check Wi-Fi";
    }
}

static void sync_speech_timing(void)
{
    if (!released_us || speech_timed || !atomic_load(&voice_busy)) return;
    sugarat_audio_status_t status;
    if (sugarat_audio_get_status(&status) && status.out_active && status.out_level_percent > 0) {
        speech_timed = true;
        ESP_LOGI("saycraft", "release_to_first_voice_ms=%lld", (esp_timer_get_time() - released_us) / 1000);
    }
}

static void report_app_failure(bool retry, const char *diagnostic, const char *source)
{
    snprintf(app_retry_source, SAYCRAFT_SCRIPT_MAX, "%s", retry && source ? source : "");
    app_retry_diagnostic = retry ? diagnostic : NULL;
    app_retry_pending = retry;
    app_failure_pending = !retry;
    notice = retry ? "Retrying app" : "App couldn't load";
}

static void start_app_retry(int64_t now)
{
    app_retry_pending = false;
    notice = NULL;
    phase = PHASE_WORKING;
    turn_in_flight = true;
    worker_repairs_app = true;
    turn_id++;
    atomic_store(&worker_turn, turn_id);
    worker_voice_generation = atomic_load(&voice_generation);
    atomic_store(&voice_busy, true);
    atomic_store(&voice_error, ESP_OK);
    reset_captions();
    atomic_store(&turn_stage, SAYCRAFT_MAKING_APP);
    atomic_store(&stage_started_ms, (uint32_t)(now / 1000));
    progress_kind = PROGRESS_APP;
    last_progress_phrase = 0;
    next_progress_us = now + CREATION_PROMPT_US;
    atomic_store(&progress_turn, turn_id);
    worker_acknowledge(atomic_load(&app_repair_speech), NULL);
    ESP_LOGI("saycraft", "Retrying rejected generated app");
    xTaskNotifyGive(worker);
}

static void drain_results(void)
{
    event_t event;
    while (xQueueReceive(results, &event, 0) == pdPASS) {
        if (event.turn != turn_id) continue;
        turn_in_flight = false;
        if (ignore_turn_result) {
            if (event.err == ESP_OK && reply->kind == SAYCRAFT_REPLY_COVER) {
                free(reply->image);
                reply->image = NULL;
            }
            continue;
        }
        phase = PHASE_IDLE;
        if (event.err != ESP_OK) {
            if (event.repaired || atomic_load(&turn_stage) == SAYCRAFT_MAKING_APP) {
                const bool retry = !event.repaired &&
                    (event.err == ESP_ERR_INVALID_RESPONSE || event.err == ESP_ERR_INVALID_SIZE ||
                     event.err == ESP_ERR_TIMEOUT);
                report_app_failure(retry, event.err == ESP_ERR_TIMEOUT
                    ? "model response did not finish before the request deadline; keep the script short"
                    : event.err == ESP_ERR_INVALID_SIZE ? "model tool arguments exceeded the size limit"
                    : "model did not return a complete, valid show_app tool call", NULL);
            } else {
                notice = failure_text(event.err);
            }
            ESP_LOGW("saycraft", "turn=%u failed: %s", (unsigned)event.turn, esp_err_to_name(event.err));
            continue;
        }
        if (reply->kind == SAYCRAFT_REPLY_APP) {
            snprintf(lua_stage, SAYCRAFT_SCRIPT_MAX, "%s", reply->lua);
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
            printf("===SCENE-LUA bytes=%u===\n%s\n", (unsigned)strlen(lua_stage), lua_stage);
#if defined(SAYCRAFT_JS_FIRMWARE)
            if (bench_reject_apps) {
                bench_reject_apps--;
                snprintf(lua_stage, SAYCRAFT_SCRIPT_MAX, "%sfunction frame() {", SAYCRAFT_JS_SOURCE_PREFIX);
            }
#endif
#endif
            const char *diagnostic;
            if (install_scene(lua_stage, &diagnostic)) {
                notice = NULL;
                dwell_until_us = esp_timer_get_time() + DWELL_US;
            } else {
                report_app_failure(!event.repaired, diagnostic, lua_stage);
            }
        } else if (reply->kind == SAYCRAFT_REPLY_COVER) {
            notice = NULL;
            show_cover(reply->image);
            reply->image = NULL;
            completion_pending = COMPLETION_COVER;
        } else if (reply->kind == SAYCRAFT_REPLY_IMAGE_CREATE_FAILED) {
            notice = "Couldn't create image";
        } else if (reply->kind == SAYCRAFT_REPLY_IMAGE_OPEN_FAILED) {
            notice = "Couldn't open image";
        } else if (reply->kind == SAYCRAFT_REPLY_PANEL) {
            notice = NULL;
            pending_device_panel = reply->panel;
        } else {
            notice = NULL;
        }
    }
}

static void drain_audio_events(void)
{
    sugarat_audio_event_t audio;
    if (xQueueReceive(audio_events, &audio, 0) != pdPASS) return;
    if (app_audio != APP_AUDIO_IDLE) {
        if (app_audio == APP_AUDIO_RECORD && !app_audio_abandon) {
            size_t samples;
            const int16_t *pcm = sugarat_audio_get_recording(&samples);
            if (audio.error == ESP_OK && pcm) {
                memcpy(app_clip, pcm, samples * sizeof(*pcm));
                app_clip_samples = samples;
            }
        }
        if (app_audio != APP_AUDIO_TONE && !app_audio_abandon)
            app_audio_error = audio.error != ESP_OK;
#if defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
        if (app_audio == APP_AUDIO_RECORD || app_audio == APP_AUDIO_PLAY) {
            const char *operation = app_audio == APP_AUDIO_RECORD ? "record" : "play";
            uint16_t peak = 0;
            for (size_t i = 0; i < app_clip_samples; i++) {
                const unsigned magnitude = abs(app_clip[i]);
                if (magnitude > peak) peak = magnitude;
            }
            ESP_LOGI("saycraft", "Recorder %s done: %lu ms, peak=%u, result=%s", operation,
                     (unsigned long)audio.duration_ms, peak, esp_err_to_name(audio.error));
        }
#endif
        app_audio = APP_AUDIO_IDLE;
        app_audio_abandon = app_audio_stop = false;
        return;
    }
    if (audio.operation != SUGARAT_AUDIO_STATE_RECORDING || capture == CAP_FREE) return;
    const bool was_active = capture == CAP_ACTIVE;
    capture = CAP_FREE; /* the stop or completion event releases capture ownership */
    if (was_active || send_pending) {
        if (audio.error == ESP_OK) {
            recording_ready = true;
            if (send_pending) dispatch_turn();
        } else {
            send_pending = false;
            phase = PHASE_IDLE;
            listening = false;
            notice = "Mic unavailable";
        }
    }
}

static void prepare_acknowledgment(void)
{
    if (ack_prepared || atomic_load(&voice_busy)) return;
    const voice_job_t job = {.kind = VOICE_WARM_ACK, .generation = atomic_load(&voice_generation)};
    ack_prepared = xQueueSend(voice_jobs, &job, 0) == pdPASS;
}

static void speak_welcome(int64_t now)
{
    welcome_until_us = now + WELCOME_CARD_US;
    released_us = 0;
    atomic_store(&voice_busy, true);
    reset_captions();
    worker_speech(WELCOME_SPEECH, NULL);
    worker_speech("", NULL);
}

static void voice_swipe(lv_event_t *event)
{
    (void)event;
    if (on_app || input_blocked() || !wifi_ready || phase == PHASE_LISTENING || send_pending ||
        capture != CAP_FREE || dwell_until_us || completion_pending || saycraft_key_is_pressed(&key)) return;
    lv_indev_t *input = lv_indev_get_act();
    if (!input) return;
    const lv_dir_t direction = lv_indev_get_gesture_dir(input);
    if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) return;
    if (phase == PHASE_WORKING) {
        sugarat_audio_status_t audio;
        sugarat_audio_get_status(&audio);
        if (!audio.out_active) return;
    }
    stop_voice();
    requested_voice = (requested_voice + (direction == LV_DIR_LEFT ? 1 : VOICE_COUNT - 1)) % VOICE_COUNT;
    voice_name_started_us = esp_timer_get_time();
    lv_label_set_text_static(voice_name_label, VOICES[requested_voice].name);
    lv_obj_set_style_opa(voice_name_label, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(voice_name_label, LV_OBJ_FLAG_HIDDEN);
    preview_voice = true;
}

static void update_idle(int64_t now)
{
    const bool eligible = wifi_ready && !wifi_restoring && !on_app && !input_blocked() &&
        !sdgoods_cc_is_open() && phase == PHASE_IDLE && capture == CAP_FREE && !send_pending &&
        !dwell_until_us && !retry_pending && !notice && app_audio == APP_AUDIO_IDLE &&
        !atomic_load(&voice_busy) && !saycraft_key_is_pressed(&key);
    idle_message = saycraft_idle_update(&idle_state, now, eligible);
#ifdef SAYCRAFT_JS_FIRMWARE
    if (idle_message != SAYCRAFT_IDLE_WELCOME) idle_message = SAYCRAFT_IDLE_NONE;
#endif
    if (idle_message == SAYCRAFT_IDLE_WELCOME) {
        speak_welcome(now);
        ESP_LOGI("saycraft", "Welcome queued after Wi-Fi connection");
    } else if (preview_voice && wifi_ready && !on_app && !input_blocked() &&
               !sdgoods_cc_is_open() && phase == PHASE_IDLE && capture == CAP_FREE &&
               !dwell_until_us && !retry_pending && !atomic_load(&voice_busy) &&
               !saycraft_key_is_pressed(&key)) {
        preview_voice = false;
        notice = NULL;
        if (requested_voice != atomic_exchange(&selected_voice, requested_voice)) ack_prepared = false;
        speak_welcome(now);
        ESP_LOGI("saycraft", "Voice preview: %s", current_voice_id());
    } else if (eligible) {
        prepare_acknowledgment();
    }
}

static void wifi_connected(lv_obj_t *screen, const sugarat_wifi_event_t *event, void *data)
{
    (void)event;
    (void)data;
    network = NULL;
    wifi_ready = true;
    wifi_restoring = false;
#ifdef SAYCRAFT_JS_FIRMWARE
    wifi_ever_ready = true;
    saycraft_reminders_online();
#endif
    notice = NULL;
    if (orb) {
        orb_start_at_size(orb, LISTENING_RADIUS);
        memset(framebuffer, 0, ORB_SIZE * ORB_SIZE * sizeof(*framebuffer));
    }
    show_conv();
    lv_obj_del_async(screen);
    ESP_LOGI("saycraft", "network route: conversation after setup");
}

static void open_wifi_panel(bool automatic)
{
#ifdef SAYCRAFT_JS_FIRMWARE
    if (wifi_ready) saycraft_reminders_disconnected();
#endif
    wifi_ready = false;
    sugarat_wifi_ui_config_t config = sugarat_wifi_ui_default_config();
    config.on_connected = wifi_connected;
    config.notify_current_connection = automatic;
    network = sugarat_wifi_ui_create_with_config(wifi, &config);
    if (!network) {
        show_conv();
        notice = "Wi-Fi unavailable";
        next_wifi_check_us = esp_timer_get_time() + 5000000;
        return;
    }
    lv_scr_load(network);
    sdgoods_app_shell_bind(network);
    ESP_LOGI("saycraft", "network route: setup");
}

static void update_network_route(int64_t now)
{
#ifdef SAYCRAFT_ORB_BENCH
    if (orb_bench_running()) return;
#endif
    if (network || now < next_wifi_check_us) return;
    next_wifi_check_us = now + WIFI_POLL_US;

    sugarat_wifi_snapshot_t snapshot;
    sugarat_wifi_snapshot(wifi, &snapshot);
    const bool previous = wifi_restoring;
#ifdef SAYCRAFT_JS_FIRMWARE
    const bool was_ready = wifi_ready;
#endif
    wifi_restoring = snapshot.restoring || snapshot.phase == SW_CONNECTING || snapshot.phase == SW_SCANNING;
    wifi_ready = snapshot.phase == SW_CONNECTED && snapshot.saved && !snapshot.portal;
    if (wifi_ready) {
        wifi_restoring = false;
#ifdef SAYCRAFT_JS_FIRMWARE
        wifi_ever_ready = true;
        saycraft_reminders_online();
#endif
        if (previous) ESP_LOGI("saycraft", "network route: conversation after stored Wi-Fi");
        return;
    }
#ifdef SAYCRAFT_JS_FIRMWARE
    if (was_ready) saycraft_reminders_disconnected();
    if (snapshot.saved && (wifi_ever_ready || reminder_clock.count)) return;
#endif
    if (wifi_restoring || (on_app && !on_cover) || snapshot.phase == SW_SCANNING || input_blocked() ||
        phase != PHASE_IDLE || capture != CAP_FREE || atomic_load(&voice_busy) || saycraft_key_is_pressed(&key)) return;

    open_wifi_panel(true);
}

static void open_requested_panel(void)
{
    if (input_blocked() || phase != PHASE_IDLE || capture != CAP_FREE ||
        app_audio == APP_AUDIO_RECORD || app_audio == APP_AUDIO_PLAY || atomic_load(&voice_busy)) return;
    const saycraft_panel_t from_lua = scene_take_panel();
    const saycraft_panel_t panel = pending_device_panel != SAYCRAFT_PANEL_NONE ? pending_device_panel : from_lua;
    pending_device_panel = SAYCRAFT_PANEL_NONE;
    if (panel == SAYCRAFT_PANEL_NONE) return;
    interrupt_app();
#ifdef SAYCRAFT_JS_FIRMWARE
    scene_pause_motion();
#endif
    if (panel == SAYCRAFT_PANEL_WIFI) {
        open_wifi_panel(false);
        return;
    }

    sugarat_wifi_snapshot_t snapshot;
    sugarat_wifi_snapshot(wifi, &snapshot);
    if (snapshot.phase != SW_CONNECTED || snapshot.portal) {
        show_conv();
        notice = "Connect to Wi-Fi";
        return;
    }
    cover_panel = saycraft_cover_panel_open(snapshot.ip, close_cover_panel);
    if (!cover_panel) {
        show_conv();
        notice = "Upload unavailable";
        return;
    }
    lv_scr_load(cover_panel);
    sdgoods_app_shell_bind(cover_panel);
    ESP_LOGI("saycraft", "Cover upload panel ready");
}

static void update_app_recorder(void)
{
    const scene_recorder_action_t action = scene_take_recorder_action();
    sugarat_audio_status_t audio;
    sugarat_audio_get_status(&audio);
    if (action == SCENE_REC_STOP && (app_audio == APP_AUDIO_RECORD || app_audio == APP_AUDIO_PLAY))
        app_audio_stop = true;
    if (app_audio_stop &&
        (audio.state == SUGARAT_AUDIO_STATE_RECORDING || audio.state == SUGARAT_AUDIO_STATE_PLAYING))
        sugarat_audio_stop();
    if (on_app && !on_cover && !input_blocked() && phase == PHASE_IDLE && capture == CAP_FREE &&
        app_audio == APP_AUDIO_IDLE && !atomic_load(&voice_busy) && audio.state == SUGARAT_AUDIO_STATE_IDLE) {
#ifdef SAYCRAFT_JS_FIRMWARE
        if (scene_wants_mic_level()) return;
#endif
        if (action == SCENE_REC_RECORD) {
            if (!app_clip) app_clip = psram_alloc(RECORD_MS * SUGARAT_AUDIO_SAMPLE_RATE / 1000 * sizeof(*app_clip));
            app_audio_error = !app_clip || sugarat_audio_record_raw(RECORD_MS, RECORDER_MIC_SHIFT) != ESP_OK;
            if (!app_audio_error) {
                app_clip_samples = 0;
                app_audio = APP_AUDIO_RECORD;
            }
        } else if (action == SCENE_REC_PLAY && app_clip_samples) {
            app_audio_error = sugarat_audio_play_pcm(app_clip, app_clip_samples) != ESP_OK;
            if (!app_audio_error) app_audio = APP_AUDIO_PLAY;
        }
    }
    const char *state = app_audio_stop ? "stopping" : app_audio == APP_AUDIO_RECORD ? "recording" :
        app_audio == APP_AUDIO_PLAY ? "playing" : app_audio_error ? "error" : app_clip_samples ? "ready" : "idle";
    const uint32_t ms = app_audio == APP_AUDIO_RECORD ? audio.progress_ms
        : app_clip_samples * 1000 / SUGARAT_AUDIO_SAMPLE_RATE;
    scene_set_recorder_status(state, ms);
}

#ifdef SAYCRAFT_VOICE_BENCH
static void run_recorder_bench(void)
{
    const unsigned command = atomic_exchange(&recorder_bench_command, 0);
#ifdef SAYCRAFT_SERVICE_BENCH
    if (command == 'J') {
        ESP_LOGI("saycraft", "Test Wi-Fi stop: %s", esp_err_to_name(esp_wifi_stop()));
    } else if (command == '>') {
        snprintf(lua_stage, SAYCRAFT_SCRIPT_MAX, "%s%s", SAYCRAFT_JS_SOURCE_PREFIX,
                 "function frame(){return {theme:'mint',items:[{type:'title',text:'Meeting test'}]}}"
                 "function action(){}");
        if (install_scene(lua_stage, NULL)) {
            show_app();
            ESP_LOGI("saycraft", "Service test app ready");
        }
    }
#else
    const unsigned packet = atomic_exchange(&scene_bench_packet, 0);
    if (packet && on_app && !on_cover) {
        unsigned step = (packet >> 18) & 3;
        scene_bench_touch(step, packet & 0x1ff, (packet >> 9) & 0x1ff);
        ESP_LOGI("saycraft", "scene bench touch step=%u", step);
    }
    if (command == ':' || command == ';') {
        bench_reject_apps = command == ':' ? 1 : 2;
        return;
    }
    if (command == '(' || command == ')') {
        bench_key_until_us = esp_timer_get_time() + (command == '(' ? 130000 : 7600000);
        return;
    }
    if (command == '<' || command == '+') {
        const bool left = command == '<';
        sdgoods_tap_synth_now(left ? 260 : 100, 180, left ? -28 : 28, 0, 5);
        return;
    }
#ifdef SAYCRAFT_JS_FIRMWARE
    if (command == '>') {
        extern const char sample_car[] asm("_binary_low_poly_car_js_start");
        snprintf(lua_stage, SAYCRAFT_SCRIPT_MAX, "%s%s", SAYCRAFT_JS_SOURCE_PREFIX, sample_car);
        if (install_scene(lua_stage, NULL)) {
            show_app();
            ESP_LOGI("saycraft", "Low-poly benchmark car ready");
        }
        return;
    }
#endif
    if (command == '[') {
        const char *script = "device_panel('cover'); function frame(t) "
            "button(180,154,164,48,'Upload cover'); button(180,218,164,48,'Wi-Fi settings') "
            "end; function tap(x,y,t) if y<186 then device_panel('cover') "
            "else device_panel('wifi') end end";
        if (install_scene(script, NULL)) {
            show_app();
            ESP_LOGI("saycraft", "Device panel diagnostic app ready");
        }
    } else if (command == ']' || command == '}') {
        if (on_app && !on_cover) scene_bench_tap(180, command == ']' ? 154 : 218);
    } else if (command == '!') {
        const char *script =
            "function frame(t) local s,ms=recorder(); local active=s=='recording' or s=='playing'; "
            "local mint,red,ink=0x9affcc,0xff7779,0xffffff; local accent=s=='recording' and red or mint; "
            "text(180,86,'Voice Recorder',ink,20); "
            "text(180,145,tostring(math.floor(ms/1000))..' s',ink,32); "
            "local label={idle='Tap Record',recording='Recording',stopping='Saving',ready='Ready to play',"
            "playing='Playing',error='Audio unavailable'}; text(180,187,label[s],accent,14); "
            "if s=='ready' then button(118,240,108,48,'Record',mint); button(242,240,108,48,'Play',mint) "
            "elseif active then button(180,240,156,48,'Stop',accent) "
            "elseif s~='stopping' then button(180,240,156,48,'Record',mint) end end\n"
            "function tap(x,y,t) if y<216 or y>264 then return end; local s=recorder(); "
            "if s=='ready' then if x>=64 and x<=172 then recorder('record') "
            "elseif x>=188 and x<=296 then recorder('play') end "
            "elseif x>=102 and x<=258 then if s=='recording' or s=='playing' then recorder('stop') "
            "elseif s~='stopping' then recorder('record') end end end\n";
        if (install_scene(script, NULL)) {
            show_app();
            ESP_LOGI("saycraft", "Recorder diagnostic app ready");
        }
    } else if (command == '%' && app_audio == APP_AUDIO_IDLE && app_clip_samples) {
        printf("===PCM-BEGIN %u===\n", (unsigned)app_clip_samples);
        for (size_t i = 0; i < app_clip_samples; i += 64) {
            const size_t count = app_clip_samples - i < 64 ? app_clip_samples - i : 64;
            char hex[257];
            const char *digits = "0123456789abcdef";
            for (size_t j = 0; j < count; j++) {
                const uint16_t value = (uint16_t)app_clip[i + j];
                for (unsigned k = 0; k < 4; k++) hex[4*j+k] = digits[(value >> (12-4*k)) & 15];
            }
            hex[4 * count] = 0;
            puts(hex);
        }
        puts("===PCM-END===");
    } else if (command && on_app && !on_cover) {
        const int x = command == '^' && app_clip_samples ? 118 : command == '*' ? 242 : 180;
        scene_bench_tap(x, 240);
    }
#endif
}
#endif

static void play_scene_sound(int64_t now)
{
    /* Gate first: a sound queued while the audio service is busy stays queued until it can play. */
    if (now < next_scene_sound_us || phase != PHASE_IDLE || capture != CAP_FREE ||
        app_audio != APP_AUDIO_IDLE || atomic_load(&voice_busy) || input_blocked()) return;
    sugarat_audio_status_t audio;
    if (!sugarat_audio_get_status(&audio) || audio.state != SUGARAT_AUDIO_STATE_IDLE) return;
#ifdef SAYCRAFT_JS_FIRMWARE
    if (scene_wants_mic_level()) return;
    js_sound_t sound;
    if (!scene_take_sound(&sound)) return;
    /* Rendered in PSRAM: the audio service holds this buffer for the whole playback, and
       keeping 9.6 KiB in internal DRAM costs the network stack the headroom it needs at boot. */
    static int16_t *pcm;
    if (!pcm) pcm = psram_alloc(JS_SOUND_MAX_SAMPLES * sizeof(*pcm));
    if (!pcm) return;
    const unsigned samples = js_sound_render(&sound, pcm, JS_SOUND_MAX_SAMPLES);
    if (!samples) return;
    const esp_err_t err = sugarat_audio_play_pcm(pcm, samples);
#else
    scene_sound_t sound;
    if (!scene_take_sound(&sound)) return;
    const esp_err_t err = sugarat_audio_sweep(sound.from_hz, sound.to_hz, sound.duration_ms);
#endif
    if (err == ESP_OK) {
        app_audio = APP_AUDIO_TONE;
        next_scene_sound_us = now + SCENE_SOUND_INTERVAL_US;
#if defined(SAYCRAFT_JS_FIRMWARE) && defined(SAYCRAFT_VOICE_BENCH) && !defined(SAYCRAFT_SERVICE_BENCH)
        ESP_LOGI("saycraft", "QuickJS sound played: kind=%d seq=%lu samples=%u", (int)sound.kind,
                 (unsigned long)sound.seq, samples);
#endif
    } else ESP_LOGW("saycraft", "Scene sound failed: %s", esp_err_to_name(err));
}

#ifdef SAYCRAFT_JS_FIRMWARE
static void update_reminder_alert(int64_t now)
{
    if (sdgoods_power_is_suspended()) return;
    const int played = atomic_exchange(&reminder_voice_result, 0);
    if (played && reminder_voice_id) {
        if (played > 0) {
            const bool saved = saycraft_reminder_delivered(reminder_voice_id);
            ESP_LOGI("saycraft", "Reminder voice completed id=%lu recorded=%d", (unsigned long)reminder_voice_id, saved);
        } else {
            reminder_retry_us = now + 15000000;
        }
        reminder_voice_id = 0;
    }
    saycraft_reminder_alert_t alert;
    reminder_waiting_audio = saycraft_reminder_due(now, &alert);
    if (!reminder_waiting_audio) {
        if (reminder_hide_us && now >= reminder_hide_us && !reminder_voice_id) {
            lv_obj_add_flag(reminder_label, LV_OBJ_FLAG_HIDDEN);
            reminder_hide_us = 0;
            reminder_shown = 0;
        }
        return;
    }
    if (reminder_shown != alert.id) {
        const bool standby = display_power == DISPLAY_STANDBY;
        lv_label_set_text(reminder_label, alert.title);
        lv_obj_align(reminder_label, standby ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_TOP_MID, 0, standby ? -63 : 48);
        if (!standby) lv_obj_clear_flag(reminder_label, LV_OBJ_FLAG_HIDDEN);
        reminder_shown = alert.id;
        reminder_hide_us = now + 10000000;
        ESP_LOGI("saycraft", "Reminder visible id=%lu app=%d wifi=%d", (unsigned long)alert.id, on_app, wifi_ready);
    }
    if (reminder_voice_id || now < reminder_retry_us || phase != PHASE_IDLE || capture != CAP_FREE ||
        app_audio != APP_AUDIO_IDLE || atomic_load(&voice_busy) || saycraft_key_is_pressed(&key)) return;
    if (!wifi_ready && atomic_load(&reminder_cached_id) != alert.id) return;
    if (app_mic_monitoring) stop_app_mic_level();
    sugarat_audio_status_t audio;
    if (!sugarat_audio_get_status(&audio) || audio.state != SUGARAT_AUDIO_STATE_IDLE) return;
    voice_job_t job = {
        .kind = VOICE_REMINDER, .generation = atomic_load(&voice_generation), .turn = alert.id,
    };
    saycraft_reminder_voice(&alert, job.text);
    atomic_store(&voice_busy, true);
    if (xQueueSend(voice_jobs, &job, 0) != pdPASS) {
        atomic_store(&voice_busy, false);
        return;
    }
    reminder_voice_id = alert.id;
    reminder_hide_us = now + 10000000;
}

static void update_wifi_power_save(bool quiet, bool speaking)
{
    if (!wifi_ready) return;
    if (!quiet && !speaking && !wifi_ps_overridden) return;
    if (!wifi_ps_overridden) {
        if (esp_wifi_get_ps(&normal_wifi_ps) != ESP_OK) return;
        applied_wifi_ps = normal_wifi_ps;
    }

    /* Radio wake bursts in power-save mode can couple into the badge speaker amplifier. */
    const wifi_ps_type_t desired = speaking ? WIFI_PS_NONE : quiet ? WIFI_PS_MAX_MODEM : normal_wifi_ps;
    if (desired != applied_wifi_ps) {
        if (esp_wifi_set_ps(desired) != ESP_OK) return;
        applied_wifi_ps = desired;
    }
    wifi_ps_overridden = quiet || speaking;
}

static void update_display_power(int64_t now)
{
    const bool speaking = atomic_load(&voice_busy);
    const bool idle = !input_blocked() && !sdgoods_cc_is_open() &&
        phase == PHASE_IDLE && capture == CAP_FREE && !send_pending && (!wifi_restoring || wifi_ever_ready) &&
        !dwell_until_us && !preview_voice && !saycraft_key_is_pressed(&key) &&
        (!speaking || (!on_app && reminder_voice_id)) &&
        (!on_app || on_cover || (app_audio == APP_AUDIO_IDLE && !scene_wants_mic_level() && !scene_wants_motion()));
    if (!idle || sdgoods_touch_get_state() == LV_INDEV_STATE_PRESSED || lv_disp_get_inactive_time(NULL) < 100)
        active_us = now;

    const int64_t elapsed = now - active_us;
    const display_power_t next = !on_app && elapsed >= ORB_STANDBY_US ? DISPLAY_STANDBY
        : on_cover && elapsed >= COVER_IDLE_US ? DISPLAY_COVER_IDLE
        : on_app && !on_cover && elapsed >= APP_IDLE_US ? DISPLAY_APP_IDLE
        : DISPLAY_ACTIVE;
    const bool static_orb = next == DISPLAY_STANDBY && elapsed >= ORB_STATIC_US;
    if (static_orb != standby_static) {
        standby_static = static_orb;
        ESP_LOGI("saycraft", "Standby animation %s", static_orb ? "resting" : "resumed");
    }
    const bool quiet = next == DISPLAY_STANDBY || next == DISPLAY_COVER_IDLE;
    update_wifi_power_save(quiet, speaking);

    const bool very_dim = next != DISPLAY_ACTIVE && elapsed >= DISPLAY_VERY_DIM_US;
    if (next == display_power && very_dim == display_very_dim) return;
    const display_power_t previous = display_power;
    display_power = next;

    const bool was_quiet = previous == DISPLAY_STANDBY || previous == DISPLAY_COVER_IDLE;
    if (quiet && !was_quiet) {
        if (active_cpu) (void)esp_pm_lock_release(active_cpu);
    } else if (!quiet && was_quiet) {
        if (active_cpu) (void)esp_pm_lock_acquire(active_cpu);
    }

    const uint8_t brightness = sdgoods_lcd_get_backlight();
    const uint8_t old_cap = display_very_dim ? VERY_DIM_BACKLIGHT
        : previous == DISPLAY_APP_IDLE ? APP_IDLE_BACKLIGHT : STANDBY_BACKLIGHT;
    if (previous == DISPLAY_ACTIVE || brightness != old_cap) normal_backlight = brightness;
    const uint8_t cap = very_dim ? VERY_DIM_BACKLIGHT
        : next == DISPLAY_APP_IDLE ? APP_IDLE_BACKLIGHT : STANDBY_BACKLIGHT;
    const uint8_t target = next == DISPLAY_ACTIVE || normal_backlight <= cap ? normal_backlight : cap;
    if (target != brightness) sdgoods_lcd_set_backlight(target);
    if (very_dim != display_very_dim) {
        display_very_dim = very_dim;
        ESP_LOGI("saycraft", "Display very dim %s backlight=%u", very_dim ? "entered" : "left", target);
    }
    if (next == previous) return;

    if (next == DISPLAY_STANDBY) {
        lv_obj_add_flag(reminder_label, LV_OBJ_FLAG_HIDDEN);
        next_frame_us = 0;
        arc_label = "";
    } else if (previous == DISPLAY_STANDBY) {
        next_frame_us = last_frame_us = 0;
        saycraft_standby_update(false, false, false, &reminder_clock, 0, now);
        if (reminder_shown) lv_obj_clear_flag(reminder_label, LV_OBJ_FLAG_HIDDEN);
    }
    if (next == DISPLAY_STANDBY || previous == DISPLAY_STANDBY)
        ESP_LOGI("saycraft", "Standby %s reminders=%u backlight=%u",
                 next == DISPLAY_STANDBY ? "entered" : "left", reminder_clock.count, target);
    else
        ESP_LOGI("saycraft", "Display idle: %s %s backlight=%u",
                 (next == DISPLAY_COVER_IDLE || previous == DISPLAY_COVER_IDLE) ? "cover" : "app",
                 next == DISPLAY_ACTIVE ? "left" : "entered", target);
}

static void prepare_next_reminder(int64_t now)
{
    if (!wifi_ready || atomic_load(&voice_busy) || phase != PHASE_IDLE || capture != CAP_FREE ||
        app_audio != APP_AUDIO_IDLE || (display_power == DISPLAY_STANDBY && saycraft_reminders_refresh(now))) return;
    const uint32_t id = reminder_clock.next.id;
    const unsigned voice = atomic_load(&selected_voice);
    if (!id || atomic_load(&reminder_cached_id) == id ||
        (id == prepare_id && voice == prepare_voice && now < prepare_retry_us)) return;

    voice_job_t job = {
        .kind = VOICE_PREPARE_REMINDER, .generation = atomic_load(&voice_generation), .turn = id,
    };
    saycraft_reminder_voice(&reminder_clock.next, job.text);
    if (xQueueSend(voice_jobs, &job, 0) == pdPASS) {
        prepare_id = id;
        prepare_voice = voice;
        prepare_retry_us = now + 60000000;
    }
}
#endif

static void poll(void)
{
    const int64_t now = esp_timer_get_time();
    const uint32_t dt_ms = last_tick_us ? (uint32_t)((now - last_tick_us) / 1000) : 0;
    last_tick_us = now;
#ifdef SAYCRAFT_JS_FIRMWARE
    drain_audio_events();
    if (now >= clock_poll_us) {
        clock_poll_us = now + 250000;
        (void)saycraft_reminder_clock(&reminder_clock, now);
    }
    update_reminder_alert(now);
    update_display_power(now);
#endif
    if (cover_panel || network) idle_message = saycraft_idle_update(&idle_state, now, false);
    if (cover_panel) {
        uint16_t *pixels = saycraft_cover_panel_take();
        if (pixels) {
            close_cover_panel(NULL);
            show_cover(pixels);
        } else if (saycraft_cover_panel_expired() || sdgoods_power_is_suspended() ||
                   sdgoods_app_shell_menu_is_open()) {
            close_cover_panel(NULL);
        }
        return;
    }
    if (input_blocked()) interrupt_app();
#ifndef SAYCRAFT_JS_FIRMWARE
    drain_audio_events();
#endif
#ifdef SAYCRAFT_VOICE_BENCH
    run_recorder_bench();
#endif
    update_app_recorder();
    update_network_route(now);
    if (network) return;
#ifdef SAYCRAFT_VOICE_BENCH
    if (atomic_load(&bench_count) && !turn_in_flight && phase == PHASE_IDLE && app_audio == APP_AUDIO_IDLE &&
        !atomic_load(&voice_busy) && !wifi_restoring) {
        released_us = now;
        speech_timed = false;
        ESP_LOGI("saycraft", "synthetic_release");
        stop_voice();
        show_conv();
        recording_ready = true;
        dispatch_turn();
    }
#endif

    /* A hold from a generated app keeps its screen until the gesture commits to speech. */
    const uint32_t held_ms = saycraft_key_is_pressed(&key)
        ? (uint32_t)(now / 1000) - key.press_ms : 0;
    if (phase == PHASE_LISTENING && saycraft_should_show_listening(saycraft_key_is_pressed(&key),
                                                                    held_ms, listening)) {
        if (on_app) {
            show_conv();
            preconnect_voice();
        }
        listening = true;
    }

    drain_results();
    if (send_pending && recording_ready) dispatch_turn();
    update_progress_voice(now);
    open_requested_panel();
    if (network || cover_panel) return;
    sync_speech_timing();
    if (!atomic_load(&voice_busy) && atomic_exchange(&voice_error, ESP_OK) != ESP_OK && !notice)
        notice = "Voice unavailable";

    if (dwell_until_us && now >= dwell_until_us && !atomic_load(&voice_busy)) {
        dwell_until_us = 0;
        if (have_scene && !saycraft_key_is_pressed(&key) && !input_blocked() && phase == PHASE_IDLE) {
            show_app();
            completion_pending = COMPLETION_APP;
        }
    }

    /* The generated result is on screen; announce it once the voice path and the audio hardware are free. */
    if (completion_pending != COMPLETION_NONE && phase == PHASE_IDLE && !send_pending && !wifi_restoring &&
        !atomic_load(&voice_busy) && capture == CAP_FREE && app_audio == APP_AUDIO_IDLE && !input_blocked()) {
        const completion_t completion = completion_pending;
        completion_pending = COMPLETION_NONE;
        released_us = 0;
        atomic_store(&voice_busy, true);
        reset_captions();
        worker_speech(completion == COMPLETION_APP ? atomic_load(&app_ready_speech)
                                                   : atomic_load(&cover_ready_speech), NULL);
        worker_speech("", NULL);
        ESP_LOGI("saycraft", "Completion spoken: %s", completion == COMPLETION_APP ? "app" : "cover");
    }

#ifdef SAYCRAFT_JS_FIRMWARE
    update_app_mic_level();
#endif
    if (on_app && !on_cover && have_scene) {
        scene_elapsed_ms += dt_ms;
        if (!scene_tick(scene_elapsed_ms)) {
            have_scene = false;
            notice = "Ask me to remake it";
            app_failure_pending = true;
            show_conv();
        } else {
            play_scene_sound(now);
        }
    }
#ifdef SAYCRAFT_JS_FIRMWARE
    update_rain(now);
#endif

    update_idle(now);
    const bool quiet = phase == PHASE_IDLE && !send_pending && !wifi_restoring &&
                       !atomic_load(&voice_busy);
    if (quiet && capture == CAP_FREE && app_audio == APP_AUDIO_IDLE &&
        !saycraft_key_is_pressed(&key) && !input_blocked()) {
        if (app_retry_pending) {
            start_app_retry(now);
        } else if (app_failure_pending ? wifi_ready : !on_app && retry_pending) {
            const bool failed_app = app_failure_pending;
            app_failure_pending = retry_pending = false;
            released_us = 0;
            atomic_store(&voice_busy, true);
            reset_captions();
            worker_speech(atomic_load(failed_app ? &app_failure_speech : &last_retry_speech), NULL);
            worker_speech("", NULL);
            if (failed_app) ESP_LOGI("saycraft", "App failure retry advice queued");
        }
    }
#ifdef SAYCRAFT_JS_FIRMWARE
    prepare_next_reminder(now);
    if (!on_app) draw_orb();
#else
    if (!on_app) draw_orb();
#endif
}

static float arc_ink(const lv_color_t *pixels, int x, int y)
{
    if (x < 0 || x >= ARC_SOURCE_W || y < 0 || y >= ARC_SOURCE_H) return 0;
    return lv_color_brightness(pixels[y * ARC_SOURCE_W + x]);
}

/* The Agent Beta projection maps a straight LVGL label into a circular strip. */
static bool build_status_arc(const char *title, bool animated, const lv_font_t *font, bool lower)
{
    char text[104];
    const int text_bytes = snprintf(text, sizeof(text), "%s%s", title, animated ? "..." : "");
    if (text_bytes < 0 || (size_t)text_bytes >= sizeof(text)) return false;
    lv_point_t label_size, title_size;
    lv_txt_get_size(&label_size, text, font, 0, 0, ARC_SOURCE_W, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&title_size, title, font, 0, 0, ARC_SOURCE_W, LV_TEXT_FLAG_NONE);
    if (label_size.x >= ARC_SOURCE_W || label_size.y >= ARC_SOURCE_H) return false;

    if (!arc_pixels) arc_pixels = psram_alloc(ARC_SOURCE_W * ARC_SOURCE_H * sizeof(*arc_pixels));
    if (!status_arc) status_arc = psram_alloc(ARC_PHASES * ARC_W * ARC_H);
    if (!arc_pixels || !status_arc) return false;
    if (!arc_canvas) {
        arc_canvas = lv_canvas_create(conv);
        lv_obj_add_flag(arc_canvas, LV_OBJ_FLAG_HIDDEN);
        lv_canvas_set_buffer(arc_canvas, arc_pixels, ARC_SOURCE_W, ARC_SOURCE_H, LV_IMG_CF_TRUE_COLOR);
    }
    lv_canvas_fill_bg(arc_canvas, lv_color_black(), LV_OPA_COVER);
    lv_draw_label_dsc_t style;
    lv_draw_label_dsc_init(&style);
    style.font = font;
    style.color = lv_color_white();
    lv_canvas_draw_text(arc_canvas, 0, 0, ARC_SOURCE_W, &style, text);
    const float radius = lower ? 146.0f : ARC_RADIUS;
    const float outer = radius + font->line_height * 0.5f;
    const float inner = radius - font->line_height * 0.5f;
    const float dot_width = fmaxf(1.0f, (label_size.x - title_size.x) / (float)ARC_PHASES);

    memset(status_arc, 0, ARC_PHASES * ARC_W * ARC_H);
    for (int y = 0; y < ARC_H; y++) {
        const float dy = lower ? ORB_SIZE * 0.5f - ARC_Y - ARC_H + y + 0.5f :
                                ORB_SIZE * 0.5f - (ARC_Y + y + 0.5f);
        for (int x = 0; x < ARC_W; x++) {
            const float dx = ARC_X + x + 0.5f - ORB_SIZE * 0.5f;
            const float distance = sqrtf(dx * dx + dy * dy);
            const float v = lower ? distance - inner : outer - distance;
            if (v < 0 || v >= label_size.y) continue;
            const float u = atan2f(dx, dy) * radius + label_size.x * 0.5f;
            if (u < 0 || u >= label_size.x) continue;
            const int ix = (int)u, iy = (int)v;
            const float fx = u - ix, fy = v - iy;
            const float top = arc_ink(arc_pixels, ix, iy) * (1 - fx) + arc_ink(arc_pixels, ix + 1, iy) * fx;
            const float bottom = arc_ink(arc_pixels, ix, iy + 1) * (1 - fx) + arc_ink(arc_pixels, ix + 1, iy + 1) * fx;
            const float coverage = top * (1 - fy) + bottom * fy;
            const int dot = !animated || u < title_size.x ? -1 : (int)((u - title_size.x) / dot_width);
            for (int phase = 0; phase < ARC_PHASES; phase++) {
                const float gain = dot < 0 || dot == phase ? 1.0f : (dot == (phase + 1) % ARC_PHASES ? 0.35f : 0.16f);
                status_arc[phase * ARC_W * ARC_H + y * ARC_W + x] = (uint8_t)(coverage * gain);
            }
        }
    }
    return true;
}

static void build_screens(void)
{
    conv = lv_obj_create(NULL);
    lv_obj_add_flag(conv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(conv, voice_swipe, LV_EVENT_GESTURE, NULL);
    lv_obj_set_style_bg_color(conv, lv_color_black(), 0);
    lv_obj_clear_flag(conv, LV_OBJ_FLAG_SCROLLABLE);
    framebuffer = heap_caps_calloc(ORB_SIZE * ORB_SIZE, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    orb = framebuffer ? orb_create(&ORB_PARAMS, orb_texture_start, psram_alloc, heap_caps_free,
                                   esp_random())
                      : NULL;
    if (orb) {
        orb_image = lv_img_create(conv);
        frame_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
        frame_dsc.header.w = ORB_SIZE;
        frame_dsc.header.h = ORB_SIZE;
        frame_dsc.data_size = ORB_SIZE * ORB_SIZE * sizeof(uint16_t);
        frame_dsc.data = (const uint8_t *)framebuffer;
        lv_img_set_src(orb_image, &frame_dsc);
        lv_obj_clear_flag(orb_image, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    } else {
        ESP_LOGE("saycraft", "orb buffers unavailable; voice remains available");
        orb_image = lv_obj_create(conv);
        lv_obj_remove_style_all(orb_image);
    }

    voice_name_label = lv_label_create(conv);
    lv_label_set_text_static(voice_name_label, "");
    lv_obj_set_style_text_font(voice_name_label, &saycraft_voice_font, 0);
    lv_obj_set_style_text_color(voice_name_label, lv_color_hex(0x112e38), 0);
    lv_obj_set_style_bg_opa(voice_name_label, LV_OPA_TRANSP, 0);
    lv_obj_center(voice_name_label);
    lv_obj_clear_flag(voice_name_label, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(voice_name_label, LV_OBJ_FLAG_HIDDEN);

    app = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(app, lv_color_black(), 0);
    lv_obj_clear_flag(app, LV_OBJ_FLAG_SCROLLABLE);
    canvas = lv_obj_create(app);
    lv_obj_remove_style_all(canvas);
    lv_obj_set_size(canvas, 360, 360);
    lv_obj_set_pos(canvas, 0, 0);
    lv_obj_clear_flag(canvas, LV_OBJ_FLAG_SCROLLABLE);
#ifdef SAYCRAFT_JS_FIRMWARE
    saycraft_standby_init(conv);
    reminder_label = lv_label_create(conv);
    lv_obj_set_width(reminder_label, 220);
    lv_obj_set_style_text_font(reminder_label, &saycraft_caption_font, 0);
    lv_obj_set_style_text_color(reminder_label, lv_color_hex(0xc9f5e7), 0);
    lv_obj_set_style_text_align(reminder_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(reminder_label, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_add_flag(reminder_label, LV_OBJ_FLAG_HIDDEN);
#endif
}

void app_main(void)
{
    gpio_config_t battery = {
        .pin_bit_mask = 1ULL << BOARD_BAT_CONTROL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&battery));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_BAT_CONTROL_GPIO, BOARD_BAT_CONTROL_LATCH_LEVEL));
    sdgoods_lcd_init_panel();
    sdgoods_lcd_apply_vendor_madctl();
    sdgoods_key_init();
    sdg_i18n_init();
    sdgoods_lvgl_init();
    ESP_ERROR_CHECK(saycraft_caption_font_init() && saycraft_voice_font_init() ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(sdgoods_touch_init());
    ESP_ERROR_CHECK(sdgoods_hw_info_init());
    sdgoods_app_shell_init();
#ifdef SAYCRAFT_JS_FIRMWARE
    saycraft_reminders_init();
#if CONFIG_PM_ENABLE
    const esp_pm_config_t power = { .max_freq_mhz = 240, .min_freq_mhz = 80 };
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "saycraft_ui", &active_cpu) == ESP_OK) {
        if (esp_pm_configure(&power) == ESP_OK) {
            (void)esp_pm_lock_acquire(active_cpu);
        } else {
            esp_pm_lock_delete(active_cpu);
            active_cpu = NULL;
        }
    }
#endif
#endif

#ifdef SAYCRAFT_VOICE_BENCH
    bench_pcm = psram_alloc(RECORD_MS * 32);
    ESP_ERROR_CHECK(bench_pcm ? ESP_OK : ESP_ERR_NO_MEM);
#endif
    results = xQueueCreate(2, sizeof(event_t));
    audio_events = xQueueCreate(1, sizeof(sugarat_audio_event_t));
    voice_jobs = xQueueCreate(4, sizeof(voice_job_t));
    voice_audio_lock = xSemaphoreCreateMutex();
    turn_pcm = psram_alloc(RECORD_MS * SUGARAT_AUDIO_SAMPLE_RATE / 1000 * sizeof(*turn_pcm));
    worker_transcript_text = psram_alloc(SAYCRAFT_TRANSCRIPT_MAX + 1);
    transcript_updates = xQueueCreate(1, sizeof(caption_update_t));
    speech_updates = xQueueCreate(1, sizeof(caption_update_t));
    reply = psram_alloc(sizeof(*reply));
    lua_stage = psram_alloc(SAYCRAFT_SCRIPT_MAX);
    app_retry_source = psram_alloc(SAYCRAFT_SCRIPT_MAX);
    current_lua = psram_alloc(SAYCRAFT_SCRIPT_MAX);
    ESP_ERROR_CHECK(results && audio_events && voice_jobs && voice_audio_lock && turn_pcm && worker_transcript_text && transcript_updates && speech_updates && reply && lua_stage && app_retry_source && current_lua
                        ? ESP_OK : ESP_ERR_NO_MEM);

    sugarat_audio_config_t audio = sugarat_audio_default_config();
    audio.record_max_ms = RECORD_MS;
    audio.on_event = audio_event;
    ESP_ERROR_CHECK(sugarat_audio_init(&audio));
    sugarat_wifi_config_t config = sugarat_wifi_default_config();
    ESP_ERROR_CHECK(sugarat_wifi_create(&config, &wifi));
    wifi_restoring = true;
    ESP_ERROR_CHECK(xTaskCreate(run_worker, "saycraft", WORKER_STACK_BYTES, NULL, 3, &worker) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_ERROR_CHECK(xTaskCreate(voice_worker, "saycraft_voice", 8192, NULL, 3, NULL) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    saycraft_key_reset(&key);
    build_screens();
    static const sdgoods_nav_t navigation = { show_conv, show_conv, show_conv };
    sdgoods_ui_set_nav(&navigation);
    sdgoods_apps_set_poll(poll);
    sdgoods_app_shell_set_pause_cb(interrupt_app);
    sdgoods_app_shell_set_exit_cb(interrupt_app);
    show_conv();
#ifdef SAYCRAFT_ORB_BENCH
    orb_bench_init();
#endif
    draw_orb();
    update_network_route(esp_timer_get_time());
    lv_refr_now(NULL);
    sdgoods_lcd_set_backlight(60);
#ifdef SAYCRAFT_JS_TIMER_SMOKE
    extern const char sample_timer[] asm("_binary_pomodoro_js_start");
    snprintf(lua_stage, SAYCRAFT_SCRIPT_MAX, "%s%s", SAYCRAFT_JS_SOURCE_PREFIX, sample_timer);
    const bool sample_valid = scene_start(canvas, lua_stage);
    if (sample_valid) scene_stop();
    ESP_LOGI("saycraft", "JS timer startup smoke: %s", sample_valid ? "accepted" : "rejected");
#endif
    ESP_LOGI("saycraft", "ready; key sampling wrapped, internal_free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    sdgoods_lvgl_loop();
}
