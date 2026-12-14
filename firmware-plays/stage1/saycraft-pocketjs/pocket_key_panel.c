// SPDX-License-Identifier: Apache-2.0
#include "pocket_key_panel.h"

#include "creds.h"
#include "sdgoods_app_shell.h"

static lv_obj_t *screen;
static lv_obj_t *return_screen;
static lv_obj_t *field;
static lv_obj_t *message;

bool pocket_key_panel_active(void)
{
    return screen != NULL;
}

static void finish_key_entry(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_READY) {
        const esp_err_t error = saycraft_creds_save(lv_textarea_get_text(field));
        if (error != ESP_OK) {
            lv_label_set_text(message, error == ESP_ERR_INVALID_ARG ? "Enter a valid key" : "Could not save key");
            return;
        }
    }
    lv_textarea_set_text(field, "");
    lv_obj_t *closed = screen;
    screen = NULL;
    lv_scr_load(return_screen);
    sdgoods_app_shell_bind(return_screen);
    lv_obj_del_async(closed);
}

void pocket_key_panel_open(lv_obj_t *back)
{
    if (screen) return;
    return_screen = back;
    screen = lv_obj_create(NULL);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(screen);
#ifdef SAYCRAFT_MINIMAX_CN
    lv_label_set_text(title, "MiniMax China");
#else
    lv_label_set_text(title, "MiniMax International");
#endif
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 57);

    field = lv_textarea_create(screen);
    lv_obj_set_width(field, 254);
    lv_obj_align(field, LV_ALIGN_TOP_MID, 0, 87);
    lv_textarea_set_one_line(field, true);
    lv_textarea_set_max_length(field, SAYCRAFT_CRED_MAX - 1);
    lv_textarea_set_password_mode(field, true);
    lv_textarea_set_password_show_time(field, 0);
#ifdef SAYCRAFT_MINIMAX_CN
    lv_textarea_set_placeholder_text(field, "China API key");
#else
    lv_textarea_set_placeholder_text(field, "International API key");
#endif

    message = lv_label_create(screen);
    lv_label_set_text(message, "Save with the check mark");
    lv_obj_align(message, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t *keyboard = lv_keyboard_create(screen);
    lv_obj_set_size(keyboard, 307, 130);
    lv_obj_align(keyboard, LV_ALIGN_TOP_MID, 0, 169);
    lv_keyboard_set_textarea(keyboard, field);
    lv_obj_add_event_cb(keyboard, finish_key_entry, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, finish_key_entry, LV_EVENT_CANCEL, NULL);

    lv_scr_load(screen);
    sdgoods_app_shell_bind(screen);
}
