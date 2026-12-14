/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdint.h>
#ifdef SAYCRAFT_JS_FIRMWARE
#include <stdbool.h>
#endif

#ifndef SAYCRAFT_SCRIPT_MAX
#define SAYCRAFT_SCRIPT_MAX 8192
#endif
/** Longest assistant text kept for speech and session context, in UTF-8 bytes including the terminator. */
#define SAYCRAFT_TEXT_MAX 512

/** Built-in panels that generated apps can open after a tap. */
typedef enum {
    SAYCRAFT_PANEL_NONE, SAYCRAFT_PANEL_COVER, SAYCRAFT_PANEL_WIFI,
} saycraft_panel_t;

/** The outcome of one voice turn. */
typedef enum {
    SAYCRAFT_REPLY_TEXT = 0, /* an answer or one clarifying question; never installed as Lua */
    SAYCRAFT_REPLY_APP,      /* one complete show_app tool call that passed validation */
    SAYCRAFT_REPLY_COVER,    /* decoded 360px cover owned by the caller */
    SAYCRAFT_REPLY_PANEL,     /* built-in device panel */
    SAYCRAFT_REPLY_NO_SPEECH, /* the completed capture yielded no recognized speech */
    SAYCRAFT_REPLY_IMAGE_CREATE_FAILED, /* image generation returned no usable cover address */
    SAYCRAFT_REPLY_IMAGE_OPEN_FAILED,   /* generated cover could not be downloaded or decoded */
} saycraft_reply_kind_t;

/** Result of one turn. Only the payload selected by kind is populated. */
typedef struct {
    saycraft_reply_kind_t kind;
    char text[SAYCRAFT_TEXT_MAX];
    char lua[SAYCRAFT_SCRIPT_MAX];
    uint16_t *image;
    saycraft_panel_t panel;
#ifdef SAYCRAFT_JS_FIRMWARE
    bool bottle_allowed;
    bool flight_first_tap;
#endif
} saycraft_reply_t;
