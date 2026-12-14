/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "reply.h"
#include "js_sound.h"

#define SAYCRAFT_SCRIPT_MAX 8192

#ifdef SAYCRAFT_JS_FIRMWARE
/** Takes the pending sound, whether it came from a committed tap or a frame request. */
bool scene_take_sound(js_sound_t *sound);

/** Stops app-owned IMU sampling when the scene leaves the foreground. */
void scene_pause_motion(void);

/** Reports whether the current view requests live microphone levels. */
bool scene_wants_mic_level(void);

/** Reports whether the current view requests local rain ambience. */
bool scene_wants_rain(void);

/** Reports whether the current view uses device motion, including native maze and vessel physics. */
bool scene_wants_motion(void);

/** Supplies a measured dBFS sample for the next frame, or NULL to clear it. */
void scene_set_mic_level(const float *dbfs);

/** Reports whether the installed QuickJS app has a 3D scene. */
bool scene_has_3d(void);

/**
 * Starts a QuickJS scene only after its validation and first paint succeed.
 * @param view Screen content container.
 * @param source Complete scene source with its runtime prefix.
 * @param bottle_allowed Whether this request allows a visible bottle.
 * @param flight_first_tap Whether the opening must show artwork and enter animated flight on the first tap.
 * @param failure Optional output for a static diagnostic on rejection, or NULL on success.
 * @returns Whether the candidate replaced the active scene.
 */
bool scene_start_for_request(lv_obj_t *view, const char *source, bool bottle_allowed,
                             bool flight_first_tap, const char **failure);

/** Reports the currently rendered container. Called from the display task. */
bool scene_has_bottle(void);
#else
/** A short tone or frequency sweep rendered by the badge audio service. */
typedef struct {
    uint16_t from_hz;
    uint16_t to_hz;
    uint16_t duration_ms;
} scene_sound_t;

/**
 * Takes the pending sound from the active scene, clearing it for the next update.
 * @param sound Receives the frequency and duration for playback.
 * @returns True when a live scene requested a sound.
 */
bool scene_take_sound(scene_sound_t *sound);
#endif

typedef enum {
    SCENE_REC_NONE,
    SCENE_REC_RECORD,
    SCENE_REC_STOP,
    SCENE_REC_PLAY,
} scene_recorder_action_t;

/** Takes the single recorder action accepted from a successful tap. */
scene_recorder_action_t scene_take_recorder_action(void);

/** Takes the pending device panel request from a successful tap, or NONE. */
saycraft_panel_t scene_take_panel(void);

/** Supplies the current recorder state and clip duration to Lua. */
void scene_set_recorder_status(const char *state, uint32_t duration_ms);

#ifdef SAYCRAFT_VOICE_BENCH
/** Invokes the same Lua event as a screen tap in the USB diagnostic build. */
void scene_bench_tap(int x, int y);

/** Submits a diagnostic press, move, release or cancel through the scene input handler. */
void scene_bench_touch(unsigned step, int x, int y);
#endif

/* Replaces the active scene after a first frame is rendered successfully. */
bool scene_start(lv_obj_t *view, const char *source);
bool scene_tick(uint32_t elapsed_ms);
void scene_stop(void);
