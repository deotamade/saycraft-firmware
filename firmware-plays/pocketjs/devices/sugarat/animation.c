// SPDX-License-Identifier: Apache-2.0
#include "pocket_ui.h"

// Only the display task advances animations. Callbacks may replace or cancel any entry.
static pui_anim_t *running;

unsigned pui_anim_count_running(void) {
    unsigned n=0;
    for(pui_anim_t *a=running;a;a=a->next) n+=!a->cancelled;
    return n;
}

pui_anim_t *pui_anim_get(void *var,pui_anim_exec_xcb_t exec) {
    for(pui_anim_t *a=running;a;a=a->next)
        if(!a->cancelled && a->var==var && (!exec || a->exec==exec)) return a;
    return NULL;
}
void pui_anim_del(void *var,pui_anim_exec_xcb_t exec) {
    for(pui_anim_t *a=running;a;a=a->next)
        if(a->var==var && (!exec || a->exec==exec)) a->cancelled=true;
}
void pui_anim_start(const pui_anim_t *source) {
    pui_anim_del(source->var,source->exec);
    pui_anim_t *a=malloc(sizeof(*a));
    if(!a) {
        pui_anim_t finish=*source;
        finish.exec(finish.var,finish.to);
        if(finish.ready)finish.ready(&finish);
        return;
    }
    *a=*source;
    a->started=pui_tick_get();
    a->last=a->from;
    a->next=running;
    running=a;
    a->exec(a->var,a->from);
}

// The launcher's legacy cubic curves use a 1024-unit scale.
static int32_t frame(const pui_anim_t *a,uint32_t elapsed) {
    float t=(float)elapsed/a->duration;
    if(a->path!=pui_anim_path_linear){
        float u=1-t;
        float first=a->path==pui_anim_path_ease_in?50:900;
        float second=a->path==pui_anim_path_ease_in?100:950;
        t=t*t*t+3*t*u*(first*u+second*t)/1024;
    }
    return a->from+lroundf((a->to-a->from)*t);
}

void pocket_animate(uint32_t now) {
    for(pui_anim_t *a=running;a;a=a->next){
        if(a->cancelled) continue;
        uint32_t elapsed=now-a->started;
        if((int32_t)elapsed<0) continue;
        bool done=elapsed>=a->duration;
        int32_t v=done?a->to:frame(a,elapsed);
        if(v!=a->last){a->last=v;a->exec(a->var,v);}
        if(done&&!a->cancelled){
            a->cancelled=true;
            if(a->ready)a->ready(a);
        }
    }
    for(pui_anim_t **p=&running;*p;){
        pui_anim_t *a=*p;
        if(a->cancelled){*p=a->next;free(a);}else p=&a->next;
    }
}
