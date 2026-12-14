// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef struct pui_anim pui_anim_t;
typedef void (*pui_anim_exec_xcb_t)(void *, int32_t);
typedef void (*pui_anim_ready_cb_t)(pui_anim_t *);
typedef enum { pui_anim_path_linear, pui_anim_path_ease_in, pui_anim_path_ease_out } pui_anim_path_cb_t;
struct pui_anim {
    void *var;
    pui_anim_exec_xcb_t exec;
    pui_anim_ready_cb_t ready;
    int32_t from, to, last;
    uint32_t duration, started;
    pui_anim_path_cb_t path;
    bool cancelled;
    pui_anim_t *next;
};
#define pui_anim_init(a) (*(a)=(pui_anim_t){0})
#define pui_anim_set_var(a,v) ((a)->var=(v))
#define pui_anim_set_exec_cb(a,v) ((a)->exec=(v))
#define pui_anim_set_ready_cb(a,v) ((a)->ready=(v))
#define pui_anim_set_values(a,x,y) ((a)->from=(x),(a)->to=(y))
#define pui_anim_set_time(a,v) ((a)->duration=(v))
#define pui_anim_set_path_cb(a,v) ((a)->path=(v))
void pui_anim_start(const pui_anim_t *);
void pui_anim_del(void *, pui_anim_exec_xcb_t);
pui_anim_t *pui_anim_get(void *, pui_anim_exec_xcb_t);
unsigned pui_anim_count_running(void);
void pocket_animate(uint32_t now);
