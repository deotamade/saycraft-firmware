/* SPDX-License-Identifier: Apache-2.0 */
#include "js_runtime.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "js_view.h"
#include "quickjs.h"
#include "arcade_ui.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#include <stdio.h>
#include <time.h>
#endif

enum {
    JS_GUEST_STACK = 12 * 1024,
    JS_LOAD_BUDGET_US = 50000,
    JS_COMPONENT_LOAD_BUDGET_US = 150000,
    JS_UPDATE_BUDGET_US = 80000,
};

struct saycraft_js_guest {
    JSRuntime *runtime;
    JSContext *context;
    JSValue frame, action, gesture;
    js_3d_geometry_t *geometry;
    js_sound_t input_sound;
    int64_t deadline_us;
    const char *failure;
    bool interrupted;
};

#ifdef ESP_PLATFORM
static void *guest_calloc(void *opaque, size_t count, size_t size)
{
    (void)opaque;
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void *guest_malloc(void *opaque, size_t size)
{
    (void)opaque;
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void *guest_realloc(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    return heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void guest_free(void *opaque, void *ptr)
{
    (void)opaque;
    free(ptr);
}

static size_t guest_usable_size(const void *ptr)
{
    // heap_caps_get_allocated_size() reports the whole block, including the block's own size
    // field, which is not part of the allocation. QuickJS grows arrays and concatenates strings
    // in place whenever the reported size fits, so reporting the whole block writes past the
    // allocation and corrupts the neighbouring block.
    const size_t block = heap_caps_get_allocated_size((void *)ptr);
    return block > sizeof(size_t) ? block - sizeof(size_t) : 0;
}

static const JSMallocFunctions guest_allocator = {
    guest_calloc, guest_malloc, guest_free, guest_realloc, guest_usable_size,
};
#endif

static int64_t now_us(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

static void report_failure(const char *stage)
{
#ifdef ESP_PLATFORM
    ESP_LOGW("saycraft", "QuickJS failed at %s", stage);
#else
    fprintf(stderr, "QuickJS failed at %s\n", stage);
#endif
}

static int interrupt(JSRuntime *runtime, void *opaque)
{
    (void)runtime;
    saycraft_js_guest_t *guest = opaque;
    if (now_us() >= guest->deadline_us) guest->interrupted = true;
    return guest->interrupted;
}

void saycraft_js_guest_close(saycraft_js_guest_t *timer)
{
    if (!timer) return;
    if (timer->context) {
        JS_FreeValue(timer->context, timer->frame);
        JS_FreeValue(timer->context, timer->action);
        JS_FreeValue(timer->context, timer->gesture);
        JS_FreeContext(timer->context);
    }
    if (timer->runtime) JS_FreeRuntime(timer->runtime);
    free(timer->geometry);
    free(timer);
}

static size_t guest_stack_budget(size_t limit)
{
#ifdef ESP_PLATFORM
    // The LVGL task also needs room for native QuickJS callbacks and exception cleanup.
    const size_t reserve = 3072;
    const uintptr_t low = (uintptr_t)pxTaskGetStackStart(NULL);
    const uintptr_t current = (uintptr_t)esp_cpu_get_sp();
    if (current <= low || current - low <= reserve) return 0;
    const size_t available = current - low - reserve;
    return available < limit ? available : limit;
#else
    return limit;
#endif
}

static bool begin_component_call(saycraft_js_guest_t *guest)
{
    if (guest->failure) return false;
    const size_t budget = guest_stack_budget(JS_GUEST_STACK);
    if (!budget) {
        report_failure("task stack budget");
        guest->failure = "task stack budget";
        return false;
    }
    JS_UpdateStackTop(guest->runtime);
    JS_SetMaxStackSize(guest->runtime, budget);
    guest->deadline_us = now_us() + JS_UPDATE_BUDGET_US;
    return true;
}

static const char *read_geometry(saycraft_js_guest_t *guest, JSValueConst factory);

static saycraft_js_guest_t *open_guest(const char *source, const char **failure)
{
    *failure = NULL;
    saycraft_js_guest_t *timer = calloc(1, sizeof(*timer));
    if (!timer) {
        *failure = "QuickJS guest allocation failed";
        report_failure(*failure);
        return NULL;
    }
    timer->frame = JS_UNDEFINED;
    timer->action = JS_UNDEFINED;
    timer->gesture = JS_UNDEFINED;
#ifdef ESP_PLATFORM
    timer->runtime = JS_NewRuntime2(&guest_allocator, NULL);
#else
    timer->runtime = JS_NewRuntime();
#endif
    const char *stage = "runtime allocation";
    const char *timeout = "source exceeded the load execution deadline";
    if (!timer->runtime) goto fail;
    JS_SetMemoryLimit(timer->runtime, 320 * 1024);
    stage = "task stack budget";
    const size_t stack_limit = guest_stack_budget(JS_GUEST_STACK);
    if (!stack_limit) goto fail;
    JS_SetMaxStackSize(timer->runtime, stack_limit);
    timer->deadline_us = now_us() + JS_LOAD_BUDGET_US;
    JS_SetInterruptHandler(timer->runtime, interrupt, timer);
    stage = "context initialization";
    timer->context = JS_NewContext(timer->runtime);
    if (!timer->context) goto fail;
    JSContext *ctx = timer->context;
    JS_UpdateStackTop(timer->runtime);
    stage = "arcade component initialization";
    timeout = "arcade components exceeded the load execution deadline";
    timer->deadline_us = now_us() + JS_COMPONENT_LOAD_BUDGET_US;
    JSValue components = JS_Eval(ctx, (const char *)ARCADE_UI, ARCADE_UI_SIZE,
                                  "arcade-ui.js", JS_EVAL_TYPE_GLOBAL);
    const bool components_loaded = !JS_IsException(components);
    JS_FreeValue(ctx, components);
    if (!components_loaded) goto fail;
    // Give the generated app its full load budget after the bundled UI loads.
    timer->deadline_us = now_us() + JS_LOAD_BUDGET_US;
    timeout = "source exceeded the load execution deadline";
    stage = "source evaluation";
    JSValue result = JS_Eval(ctx, source, strlen(source), "saycraft.js", JS_EVAL_TYPE_GLOBAL);
    const bool initialized = !JS_IsException(result);
    JS_FreeValue(ctx, result);
    if (!initialized) goto fail;
    stage = "frame/action/gesture lookup";
    const JSValue global = JS_GetGlobalObject(ctx);
    timer->frame = JS_GetPropertyStr(ctx, global, "frame");
    timer->action = JS_GetPropertyStr(ctx, global, "action");
    timer->gesture = JS_GetPropertyStr(ctx, global, "gesture");
    JSValue factory = JS_GetPropertyStr(ctx, global, "scene3d");
    JS_FreeValue(ctx, global);
    const char *geometry_failure = JS_IsException(factory) ? "scene3d lookup failed"
        : JS_IsFunction(ctx, factory) ? read_geometry(timer, factory) : NULL;
    JS_FreeValue(ctx, factory);
    if (geometry_failure || timer->interrupted) {
        stage = geometry_failure ? geometry_failure : "3D geometry exceeded the execution deadline";
        goto fail;
    }
    if (JS_IsException(timer->gesture)) goto fail;
    if (!JS_IsFunction(ctx, timer->gesture)) {
        JS_FreeValue(ctx, timer->gesture);
        timer->gesture = JS_UNDEFINED;
    }
    if (JS_IsFunction(ctx, timer->frame) &&
        (JS_IsUndefined(timer->action) || JS_IsFunction(ctx, timer->action)) &&
        !timer->interrupted) return timer;
fail:
    *failure = timer->interrupted ? timeout : stage;
    report_failure(*failure);
    saycraft_js_guest_close(timer);
    return NULL;
}

saycraft_js_guest_t *saycraft_js_guest_open(const char *source)
{
    const char *failure;
    return open_guest(source, &failure);
}

static bool ascii(JSContext *ctx, JSValueConst value, char *out, size_t capacity, bool identifier)
{
    size_t length = 0;
    const char *text = JS_IsString(value) ? JS_ToCStringLen(ctx, &length, value) : NULL;
    bool ok = text && length > 0 && length < capacity;
    for (size_t i = 0; ok && i < length; i++) {
        const unsigned char c = text[i];
        ok = identifier
            ? (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'
            : c >= ' ' && c <= '~';
    }
    if (ok) memcpy(out, text, length + 1);
    if (text) JS_FreeCString(ctx, text);
    return ok;
}

static int choice(JSContext *ctx, JSValueConst value, const char *const choices[])
{
    char text[32];
    if (!ascii(ctx, value, text, sizeof(text), false)) return -1;
    for (int i = 0; choices[i]; i++) {
        if (!strcmp(choices[i], text)) return i;
    }
    return -1;
}

static bool read_ui_text(JSContext *ctx, JSValueConst value, char *out, bool *caption_font);

static const char *read_item(JSContext *ctx, JSValueConst object, js_item_t *item)
{
    static const char *const kinds[] = {"title", "metric", "text", "row", "button", NULL};
    if (!JS_IsObject(object) || JS_IsArray(object)) return "each frame item must be an object with type and text";
    JSValue kind = JS_GetPropertyStr(ctx, object, "type");
    int index = choice(ctx, kind, kinds);
    JS_FreeValue(ctx, kind);
    if (index < 0) return "item.type must be title, metric, text, row or button";
    *item = (js_item_t){.kind = index};
    JSValue text = JS_GetPropertyStr(ctx, object, "text");
    bool valid = read_ui_text(ctx, text, item->text, &item->caption_font);
    JS_FreeValue(ctx, text);
    if (!valid) return "item.text must be 1 to 32 UTF-8 bytes using ASCII or supported Chinese text";
    if (index != JS_ROW && index != JS_BUTTON) return NULL;

    JSValue action = JS_GetPropertyStr(ctx, object, "action");
    valid = ascii(ctx, action, item->action, sizeof(item->action), true);
    JS_FreeValue(ctx, action);
    if (!valid) return "row and button action must be 1 to 16 ASCII letters, digits, underscores or hyphens";
    JSValue marked = JS_GetPropertyStr(ctx, object, index == JS_ROW ? "checked" : "secondary");
    valid = JS_IsBool(marked) || (index == JS_BUTTON && JS_IsUndefined(marked));
    item->marked = JS_IsBool(marked) && JS_ToBool(ctx, marked);
    JS_FreeValue(ctx, marked);
    if (valid) return NULL;
    return index == JS_ROW ? "row.checked must be a boolean" : "button.secondary must be a boolean or omitted";
}

static bool read_integer(JSContext *ctx, JSValueConst value, unsigned maximum, unsigned *out)
{
    double number;
    if (!JS_IsNumber(value) || JS_ToFloat64(ctx, &number, value) ||
        !(number >= 0 && number <= maximum) || floor(number) != number) return false;
    *out = (unsigned)number;
    return true;
}

static bool optional_integer(JSContext *ctx, JSValueConst object, const char *key,
                             unsigned minimum, unsigned maximum, unsigned *out)
{
    JSValue value = JS_GetPropertyStr(ctx, object, key);
    const bool valid = JS_IsUndefined(value) ||
        (read_integer(ctx, value, maximum, out) && *out >= minimum);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool read_rgb(JSContext *ctx, JSValueConst value, unsigned *out)
{
    if (JS_IsNumber(value)) return read_integer(ctx, value, 0xffffff, out);
    char text[8];
    if (!ascii(ctx, value, text, sizeof(text), false) || text[0] != '#') return false;
    const size_t digits = strlen(text + 1);
    if (digits != 3 && digits != 6) return false;
    unsigned rgb = 0;
    for (size_t i = 1; i <= digits; i++) {
        const unsigned c = text[i];
        unsigned nibble;
        if (c >= '0' && c <= '9') nibble = c - '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f') nibble = (c | 32) - 'a' + 10;
        else return false;
        rgb = digits == 3 ? (rgb << 8) | (nibble * 17) : (rgb << 4) | nibble;
    }
    *out = rgb;
    return true;
}

static bool optional_rgb(JSContext *ctx, JSValueConst object, const char *key, unsigned *out)
{
    JSValue value = JS_GetPropertyStr(ctx, object, key);
    const bool valid = JS_IsUndefined(value) || read_rgb(ctx, value, out);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool read_physics(JSContext *ctx, JSValueConst value, bool legacy_water, js_physics_spec_t *spec)
{
    if (JS_IsUndefined(value)) return true;
    if (!JS_IsObject(value) || JS_IsArray(value)) return false;

    int kind = JS_PHYSICS_LIQUID, vessel = JS_VESSEL_SCREEN;
    if (!legacy_water) {
        static const char *const kinds[] = {"", "liquid", "marbles", NULL};
        static const char *const vessels[] = {"screen", "bottle", NULL};
        JSValue field = JS_GetPropertyStr(ctx, value, "kind");
        kind = choice(ctx, field, kinds);
        JS_FreeValue(ctx, field);
        field = JS_GetPropertyStr(ctx, value, "vessel");
        if (!JS_IsUndefined(field)) vessel = choice(ctx, field, vessels);
        JS_FreeValue(ctx, field);
        if (kind <= JS_PHYSICS_NONE || vessel < 0) return false;
    }

    unsigned rgb = 0x329cdb;
    if (!optional_rgb(ctx, value, "color", &rgb)) return false;
    *spec = (js_physics_spec_t){.kind = kind, .vessel = vessel, .rgb = rgb};

    if (kind == JS_PHYSICS_LIQUID) {
        spec->fill = 500;
        if (legacy_water) {
            JSValue fill = JS_GetPropertyStr(ctx, value, "fill");
            const bool valid = read_integer(ctx, fill, 1000, &spec->fill);
            JS_FreeValue(ctx, fill);
            return valid;
        }
        return optional_integer(ctx, value, "fill", 0, 1000, &spec->fill);
    }

    spec->count = 12;
    spec->radius = 13;
    return optional_integer(ctx, value, "count", 1, JS_PHYSICS_MAX_MARBLES, &spec->count) &&
           optional_integer(ctx, value, "radius", 8, 16, &spec->radius);
}

static bool array_length(JSContext *ctx, JSValueConst value, unsigned min, unsigned max, unsigned *length)
{
    int64_t n;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &n) || n < min || n > max) return false;
    *length = n;
    return true;
}

static bool read_number(JSContext *ctx, JSValueConst value, float min, float max, float *out)
{
    double n;
    if (!JS_IsNumber(value) || JS_ToFloat64(ctx, &n, value) || !(n >= min && n <= max)) return false;
    *out = n;
    return true;
}

static bool array_number(JSContext *ctx, JSValueConst array, unsigned i, float min, float max, float *out)
{
    JSValue value = JS_GetPropertyUint32(ctx, array, i);
    const bool valid = read_number(ctx, value, min, max, out);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool array_integer(JSContext *ctx, JSValueConst array, unsigned i, unsigned max, unsigned *out)
{
    JSValue value = JS_GetPropertyUint32(ctx, array, i);
    const bool valid = read_integer(ctx, value, max, out);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool array_rgb(JSContext *ctx, JSValueConst array, unsigned i, unsigned *out)
{
    JSValue value = JS_GetPropertyUint32(ctx, array, i);
    const bool valid = read_rgb(ctx, value, out);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool array_finite_number(JSContext *ctx, JSValueConst array, unsigned index, double *out)
{
    JSValue value = JS_GetPropertyUint32(ctx, array, index);
    const bool valid = JS_IsNumber(value) && !JS_ToFloat64(ctx, out, value) && isfinite(*out);
    JS_FreeValue(ctx, value);
    return valid;
}

static bool array_angle(JSContext *ctx, JSValueConst array, unsigned index, float *out)
{
    double degrees;
    if (!array_finite_number(ctx, array, index, &degrees)) return false;
    *out = degrees < -3600 || degrees > 3600 ? fmod(degrees, 360) : degrees;
    return true;
}

static bool array_render_value(JSContext *ctx, JSValueConst array, unsigned index,
                               unsigned minimum, unsigned maximum, unsigned *out)
{
    double number;
    if (!array_finite_number(ctx, array, index, &number)) return false;
    *out = number <= minimum ? minimum : number >= maximum ? maximum : (unsigned)round(number);
    return true;
}

static bool read_vec(JSContext *ctx, JSValueConst array, unsigned i, float min, float max, js_3d_vec_t *v)
{
    return array_number(ctx,array,i,min,max,&v->x) && array_number(ctx,array,i+1,min,max,&v->y) &&
           array_number(ctx,array,i+2,min,max,&v->z);
}

static const char *read_mesh(JSContext *ctx, JSValueConst value, js_3d_geometry_t *g)
{
    static const char *const primitives[] = {"box", "sphere", "cylinder", "petal", NULL};
    if (JS_IsString(value)) {
        const int kind = choice(ctx, value, primitives);
        if (kind < 0) return "3D mesh name must be box, sphere, cylinder or petal";
        return js_3d_add_primitive(g, kind) ? NULL : "3D mesh geometry exceeds the total vertex or triangle budget";
    }
    if (!JS_IsObject(value) || JS_IsArray(value))
        return "3D mesh must be a primitive name or an object with vertices and triangles";
    JSValue vertices = JS_GetPropertyStr(ctx, value, "vertices");
    JSValue triangles = JS_GetPropertyStr(ctx, value, "triangles");
    unsigned vc = 0, input_faces = 0, fc = 0;
    const char *failure = NULL;
    if (!array_length(ctx, vertices, 3, JS_3D_VERTICES - g->vertices, &vc))
        failure = "3D mesh needs at least 3 vertices and at most 384 vertices across all meshes";
    else if (!array_length(ctx, triangles, 1, JS_3D_TRIANGLES, &input_faces))
        failure = "3D mesh needs 1 to 256 triangles";
    for (unsigned i = 0; !failure && i < vc; i++) {
        unsigned width;
        JSValue row = JS_GetPropertyUint32(ctx, vertices, i);
        js_3d_vec_t vertex = {0};
        const bool valid = array_length(ctx, row, 2, 3, &width) &&
            array_number(ctx, row, 0, -8, 8, &vertex.x) && array_number(ctx, row, 1, -8, 8, &vertex.y) &&
            (width == 2 || array_number(ctx, row, 2, -8, 8, &vertex.z));
        JS_FreeValue(ctx, row);
        if (!valid) failure = "3D mesh vertex must be [x,y] or [x,y,z] with coordinates from -8 to 8";
        else g->vertex[g->vertices + i] = vertex;
    }
    for (unsigned i = 0; !failure && i < input_faces; i++) {
        unsigned width, a, b, c;
        JSValue row = JS_GetPropertyUint32(ctx, triangles, i);
        const bool valid = array_length(ctx, row, 3, 3, &width) && array_integer(ctx, row, 0, vc - 1, &a) &&
            array_integer(ctx, row, 1, vc - 1, &b) && array_integer(ctx, row, 2, vc - 1, &c);
        JS_FreeValue(ctx, row);
        if (!valid) {
            failure = "3D triangle must contain three integer vertex indices in its own mesh starting at 0";
            break;
        }
        if (a == b || b == c || c == a) continue;

        bool duplicate = false;
        for (unsigned j = 0; j < fc && !duplicate; j++) {
            js_3d_face_t f = g->face[g->faces + j];
            duplicate = (a == f.a || a == f.b || a == f.c) &&
                        (b == f.a || b == f.b || b == f.c) &&
                        (c == f.a || c == f.b || c == f.c);
        }
        if (duplicate) continue;
        if (g->faces + fc == JS_3D_TRIANGLES) failure = "3D meshes exceed the total budget of 256 unique triangles";
        else g->face[g->faces + fc++] = (js_3d_face_t){a, b, c};
    }
    JS_FreeValue(ctx, vertices);
    JS_FreeValue(ctx, triangles);
    if (failure) return failure;
    if (!fc) return "3D mesh has no valid triangles after discarding repeated indices";
    g->meshes[g->count++] = (js_3d_mesh_t){g->vertices, vc, g->faces, fc, false};
    g->vertices += vc;
    g->faces += fc;
    return NULL;
}

static const char *read_geometry(saycraft_js_guest_t *guest, JSValueConst factory)
{
    if (!begin_component_call(guest)) return guest->failure;
    JSContext *ctx = guest->context;
    JSValue value = JS_Call(ctx, factory, JS_UNDEFINED, 0, NULL);
    JSValue meshes = JS_IsObject(value) ? JS_GetPropertyStr(ctx, value, "meshes") : JS_UNDEFINED;
    unsigned count = 0, bg = 0x111a28;
    const char *failure = NULL;
    if (JS_IsException(value)) failure = "scene3d() threw while constructing 3D geometry";
    else if (!array_length(ctx, meshes, 1, JS_3D_OBJECTS, &count))
        failure = "scene3d() must return a meshes array of 1 to 12 entries";
    else if (!optional_rgb(ctx, value, "background", &bg))
        failure = "scene3d() background must be an RGB color";
    else {
#ifdef ESP_PLATFORM
        guest->geometry = heap_caps_calloc(1, sizeof(*guest->geometry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        guest->geometry = calloc(1, sizeof(*guest->geometry));
#endif
        if (!guest->geometry) failure = "3D geometry allocation failed";
    }
    for (unsigned i = 0; !failure && i < count; i++) {
        JSValue mesh = JS_GetPropertyUint32(ctx, meshes, i);
        failure = read_mesh(ctx, mesh, guest->geometry);
        JS_FreeValue(ctx, mesh);
    }
    if (!failure) guest->geometry->background = bg;
    JS_FreeValue(ctx, meshes);
    JS_FreeValue(ctx, value);
    return failure;
}

const js_3d_geometry_t *js_view_geometry(const saycraft_js_guest_t *guest)
{
    return guest->geometry;
}

static bool array_clamped(JSContext *ctx, JSValueConst array, unsigned i, float min, float max, float *out)
{
    double n;
    if (!array_finite_number(ctx, array, i, &n)) return false;
    *out = n < min ? min : n > max ? max : (float)n;
    return true;
}

static const char *read_pose(JSContext *ctx, JSValueConst value, const js_3d_geometry_t *g, js_3d_pose_t *pose)
{
    if (JS_IsUndefined(value)) return NULL;
    if (!g) return "frame.scene3d requires a global scene3d() that defines meshes";
    if (!JS_IsObject(value) || JS_IsArray(value)) return "frame.scene3d must be an object";
    pose->yaw = 0;
    pose->pitch = 15;
    pose->distance = 6;
    JSValue camera = JS_GetPropertyStr(ctx, value, "camera");
    unsigned width;
    const bool camera_ok = JS_IsUndefined(camera) || (array_length(ctx, camera, 3, 3, &width) &&
        array_angle(ctx, camera, 0, &pose->yaw) && array_clamped(ctx, camera, 1, -85, 85, &pose->pitch) &&
        array_clamped(ctx, camera, 2, 2, 30, &pose->distance));
    JS_FreeValue(ctx, camera);
    if (!camera_ok) return "scene3d camera must contain three finite numbers: [yaw,pitch,distance]";

    JSValue objects = JS_GetPropertyStr(ctx, value, "objects");
    const char *failure = NULL;
    if (!array_length(ctx, objects, 0, JS_3D_OBJECTS, &pose->count))
        failure = "scene3d objects must be an array of up to 12 rows";
    unsigned triangles = 0;
    for (unsigned i = 0; !failure && i < pose->count; i++) {
        JSValue row = JS_GetPropertyUint32(ctx, objects, i);
        js_3d_object_t *item = &pose->objects[i];
        unsigned rgb;
        if (!array_length(ctx, row, 9, 11, &width) || width == 10)
            failure = "3D object needs 11 fields, or 9 with one uniform scale in place of sx,sy,sz";
        else if (!array_integer(ctx, row, 0, g->count - 1, &item->mesh))
            failure = "3D object references an undefined mesh; use a zero-based index into scene3d().meshes";
        else if (!read_vec(ctx, row, 1, -16, 16, &item->position))
            failure = "3D object position needs three numbers from -16 to 16";
        else if (!array_angle(ctx, row, 4, &item->rotation.x) || !array_angle(ctx, row, 5, &item->rotation.y) ||
                 !array_angle(ctx, row, 6, &item->rotation.z))
            failure = "3D object rotation needs three finite angles in degrees";
        else if (!array_clamped(ctx, row, 7, .03f, 8, &item->scale.x) ||
                 (width == 11 && (!array_clamped(ctx, row, 8, .03f, 8, &item->scale.y) ||
                                  !array_clamped(ctx, row, 9, .03f, 8, &item->scale.z))))
            failure = "3D object scale must use finite numbers";
        else if (!array_rgb(ctx, row, width - 1, &rgb))
            failure = "3D object color must be an RGB integer or hexadecimal string";
        else {
            if (width == 9) item->scale.y = item->scale.z = item->scale.x;
            item->color = rgb;
            triangles += g->meshes[item->mesh].faces;
            if (triangles > JS_3D_TRIANGLES)
                failure = "3D frame exceeds 256 triangles counting repeats; use petal or a low-triangle custom mesh";
        }
        JS_FreeValue(ctx, row);
    }
    JS_FreeValue(ctx, objects);
    pose->visible = !failure;
    return failure;
}

static const char *read_draw_command(JSContext *ctx, JSValueConst value, js_draw_t *draw)
{
    static const char *const kinds[] = {"circle", "rect", "line", "arc", "triangle", NULL};
    static const struct {
        unsigned count;
        uint16_t minimum[JS_DRAW_ARGS], maximum[JS_DRAW_ARGS];
    } fields[] = {
        [JS_DRAW_CIRCLE] = {3, {0,0,1}, {359,359,180}},
        [JS_DRAW_RECT] = {5, {0,0,1,1,0}, {359,359,360,360,180}},
        [JS_DRAW_LINE] = {5, {0,0,0,0,1}, {359,359,359,359,32}},
        [JS_DRAW_ARC] = {6, {0,0,1,0,1,1}, {359,359,180,359,719,32}},
        [JS_DRAW_TRIANGLE] = {6, {0}, {359,359,359,359,359,359}},
    };
    int64_t length;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &length) != 0)
        return "frame draw must contain nested command arrays, e.g. draw:[['circle',180,180,60,0xffffff]]";
    JSValue type = JS_GetPropertyUint32(ctx, value, 0);
    const int kind = choice(ctx, type, kinds);
    JS_FreeValue(ctx, type);
    if (kind < 0) return "frame draw command name must be circle, rect, line, arc or triangle";
    const unsigned count = fields[kind].count;
    const bool square_corners = kind == JS_DRAW_RECT && length == count + 1;
    if (!square_corners && length != count + 2 && length != count + 3)
        return "frame draw command has the wrong number of fields for its operation";

    *draw = (js_draw_t){.kind = kind, .opacity = 255};
    const unsigned coordinates = count - square_corners;
    for (unsigned i = 0; i < coordinates; i++) {
        unsigned number;
        if (!array_render_value(ctx, value, i + 1, fields[kind].minimum[i], fields[kind].maximum[i], &number))
            return "frame draw coordinates, radii, dimensions, angles and stroke widths must be finite numbers";
        draw->p[i] = (uint16_t)number;
    }
    if (kind == JS_DRAW_ARC && (draw->p[4] <= draw->p[3] ||
        draw->p[4] - draw->p[3] > 360 || draw->p[5] > draw->p[2]))
        return "frame arc requires 0 < end-start <= 360 and a stroke no wider than its radius after rounding";

    unsigned color;
    if (!array_rgb(ctx, value, coordinates + 1, &color))
        return "frame draw color must be a 24-bit RGB integer or a #RGB or #RRGGBB string";
    draw->color = color;
    if (length == count + 3) {
        unsigned opacity;
        if (!array_render_value(ctx, value, count + 2, 0, 255, &opacity))
            return "frame draw opacity must be a finite number";
        draw->opacity = opacity;
    }
    return NULL;
}

static const char *read_draw(JSContext *ctx, JSValueConst value, js_view_t *view)
{
    if (JS_IsUndefined(value)) return NULL;
    int64_t count;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &count) != 0 || count < 0)
        return "frame draw must be an array of drawing commands";
    if (count > JS_DRAW_LIMIT) count = JS_DRAW_LIMIT;
    for (int i = 0; i < count; i++) {
        JSValue command = JS_GetPropertyUint32(ctx, value, i);
        const bool single = i == 0 && JS_IsString(command);
        const char *failure = read_draw_command(ctx, single ? value : command, &view->draw[i]);
        JS_FreeValue(ctx, command);
        if (failure) return failure;
        if (single) {
            view->draw_count = 1;
            return NULL;
        }
    }
    view->draw_count = count;
    return NULL;
}

static bool read_tap_region(JSContext *ctx, JSValueConst value, js_tap_region_t *region)
{
    if (JS_IsUndefined(value)) return true;
    int64_t length;
    unsigned x, y, w, h;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &length) != 0 || length != 5 ||
        !array_integer(ctx, value, 0, 359, &x) || !array_integer(ctx, value, 1, 359, &y) ||
        !array_integer(ctx, value, 2, 360 - x, &w) || !array_integer(ctx, value, 3, 360 - y, &h) ||
        !w || !h) return false;
    JSValue action = JS_GetPropertyUint32(ctx, value, 4);
    const bool valid = ascii(ctx, action, region->action, sizeof(region->action), true);
    JS_FreeValue(ctx, action);
    region->box = (js_box_t){x, y, w, h};
    return valid;
}

static void read_preview_tap(JSContext *ctx, JSValueConst value, js_tap_region_t *region)
{
    int64_t length;
    float raw_x, raw_y;
    const js_box_t box = region->box;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &length) != 0 || length != 2 ||
        !array_number(ctx, value, 0, 0, 359, &raw_x) || !array_number(ctx, value, 1, 0, 359, &raw_y)) return;
    const int16_t x = lroundf(raw_x), y = lroundf(raw_y);
    if (x < box.x || x >= box.x + box.w || y < box.y || y >= box.y + box.h) return;
    region->preview_x = x;
    region->preview_y = y;
    region->has_preview = true;
}

static bool label_punctuation(unsigned codepoint)
{
    static const uint16_t supported[] = {
        0x2014, 0x2026, 0x3001, 0x3002, 0x300a, 0x300b, 0x300c, 0x300d,
        0xff01, 0xff08, 0xff09, 0xff0c, 0xff1a, 0xff1b, 0xff1f,
    };
    for (size_t i = 0; i < sizeof(supported) / sizeof(*supported); i++)
        if (supported[i] == codepoint) return true;
    return false;
}

static bool read_ui_text(JSContext *ctx, JSValueConst value, char *out, bool *caption_font)
{
    size_t length;
    const char *bytes = JS_IsString(value) ? JS_ToCStringLen(ctx, &length, value) : NULL;
    bool valid = bytes && length > 0 && length < JS_VIEW_TEXT;
    bool needs_caption_font = false;
    for (size_t i = 0; valid && i < length;) {
        const unsigned char first = bytes[i++];
        if (first >= ' ' && first <= '~') continue;
        if (first == 0xc2 && i < length && (unsigned char)bytes[i] == 0xb0) {
            i++;
            needs_caption_font = true;
            continue;
        }
        if (first < 0xe0 || first > 0xef || length - i < 2) {
            valid = false;
            break;
        }
        const unsigned char second = bytes[i++], third = bytes[i++];
        const unsigned codepoint = ((first & 15u) << 12) | ((second & 63u) << 6) | (third & 63u);
        valid = (second & 0xc0) == 0x80 && (third & 0xc0) == 0x80 &&
            ((codepoint >= 0x4e00 && codepoint <= 0x9fff) || label_punctuation(codepoint));
        needs_caption_font = true;
    }
    if (valid) {
        *caption_font = needs_caption_font;
        memcpy(out, bytes, length + 1);
    }
    if (bytes) JS_FreeCString(ctx, bytes);
    return valid;
}

static const char *read_label(JSContext *ctx, JSValueConst value, js_label_t *label)
{
    int64_t length;
    unsigned x, y, color, opacity = 255, size = 20;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &length) != 0 || length < 4 || length > 6 ||
        !array_render_value(ctx, value, 0, 0, 359, &x) || !array_render_value(ctx, value, 1, 0, 359, &y) ||
        !array_rgb(ctx, value, 3, &color) ||
        (length >= 5 && !array_render_value(ctx, value, 4, 0, 255, &opacity)))
        return "frame labels must be [x,y,text,rgb,opacity?,size?] with finite coordinates and opacity and a valid RGB color";
    if (length == 6) {
        JSValue field = JS_GetPropertyUint32(ctx, value, 5);
        if (JS_IsException(field)) return "frame label size could not be read; omit it to use 20";
        double requested;
        if (JS_IsNumber(field) && !JS_ToFloat64(ctx, &requested, field) && requested == 32) size = 32;
        JS_FreeValue(ctx, field);
    }
    *label = (js_label_t){.x = x, .y = y, .color = color, .opacity = opacity, .size = size};
    JSValue text = JS_GetPropertyUint32(ctx, value, 2);
    bool caption_font;
    double number;
    const bool numeric = JS_IsNumber(text) && !JS_ToFloat64(ctx, &number, text) && isfinite(number);
    JSValue display = numeric ? JS_ToString(ctx, text) : JS_DupValue(ctx, text);
    const bool valid = read_ui_text(ctx, display, label->text, &caption_font);
    JS_FreeValue(ctx, display);
    JS_FreeValue(ctx, text);
    if (valid && caption_font) label->size = 20;
    return valid ? NULL : "frame label text must be a finite number or 1 to 32 UTF-8 bytes of supported text";
}

static const char *read_labels(JSContext *ctx, JSValueConst value, js_view_t *view)
{
    if (JS_IsUndefined(value)) return NULL;
    int64_t count;
    if (!JS_IsArray(value) || JS_GetLength(ctx, value, &count) != 0 || count < 0 || count > JS_VIEW_LABELS)
        return "frame labels must be an array containing at most eight labels";
    for (int i = 0; i < count; i++) {
        JSValue label = JS_GetPropertyUint32(ctx, value, i);
        const char *failure = read_label(ctx, label, &view->labels[i]);
        JS_FreeValue(ctx, label);
        if (failure) return failure;
    }
    view->label_count = count;
    return NULL;
}

static const char *read_maze_rows(JSContext *ctx, JSValueConst rows, js_maze_spec_t *maze)
{
    int64_t count;
    if (!JS_IsArray(rows) || JS_GetLength(ctx, rows, &count) != 0 ||
        count < JS_MAZE_MIN || count > JS_MAZE_MAX) return "maze.rows must contain 5 to 15 row strings";
    maze->rows = count;
    memset(maze->cells, '#', sizeof(maze->cells));
    for (unsigned i = 0; i < maze->rows; i++) {
        char text[JS_MAZE_MAX + 1];
        JSValue row = JS_GetPropertyUint32(ctx, rows, i);
        const bool valid = ascii(ctx, row, text, sizeof(text), false);
        JS_FreeValue(ctx, row);
        if (!valid) return "each maze row must be a 5 to 15 character string of # . S E";
        const size_t length = strlen(text);
        if (length < JS_MAZE_MIN) return "each maze row must contain at least 5 cells";
        if (text[length - 1] != '#') return "each maze row must end with a # wall";
        if (length > maze->cols) maze->cols = length;
        memcpy(maze->cells[i], text, length);
    }
    switch (js_maze_validate(maze)) {
    case JS_MAZE_VALID: return NULL;
    case JS_MAZE_BAD_DIMENSIONS: return "maze dimensions must be 5 to 15 cells per side";
    case JS_MAZE_OPEN_BORDER: return "maze needs a closed # border with S and E inside it";
    case JS_MAZE_BAD_CELL: return "maze cells must use only # . S E";
    case JS_MAZE_BAD_MARKERS: return "maze needs exactly one S start and one E exit";
    case JS_MAZE_NO_ROUTE: return "maze needs a four-direction path from S to E";
    }
    return "invalid maze";
}

static const char *read_maze(JSContext *ctx, JSValueConst value, js_maze_spec_t *maze)
{
    if (JS_IsUndefined(value)) return NULL;
    if (!JS_IsObject(value) || JS_IsArray(value)) return "frame.maze must be an object with rows";
    JSValue rows = JS_GetPropertyStr(ctx, value, "rows");
    const char *failure = read_maze_rows(ctx, rows, maze);
    JS_FreeValue(ctx, rows);
    if (failure) return failure;
    unsigned reset = 0, wall = 0x386278, floor_color = 0x132133, ball = 0xffd078, goal = 0x68e5af;
    if (!optional_integer(ctx, value, "reset", 0, UINT32_MAX, &reset))
        return "maze.reset must be an unsigned 32-bit integer";
    if (!optional_rgb(ctx, value, "wall", &wall) || !optional_rgb(ctx, value, "floor", &floor_color) ||
        !optional_rgb(ctx, value, "ball", &ball) || !optional_rgb(ctx, value, "goal", &goal))
        return "maze colors must be 24-bit RGB integers or #RGB or #RRGGBB strings";
    maze->reset = reset;
    maze->wall = wall;
    maze->floor = floor_color;
    maze->ball = ball;
    maze->goal = goal;
    return NULL;
}

/**
 * Reads the optional sound request: {name:'accent',seq:12} or {type:'tone',hz:880,ms:60,seq:12}.
 * A malformed or unsupported request is ignored so a sound mistake never closes a valid app.
 */
static void read_sound(JSContext *ctx, JSValueConst value, js_sound_t *sound)
{
    static const char *const presets[] = {"", "tick", "accent", "chime", "countdown", "error", "knock", NULL};
    static const char *const tone_types[] = {"tone", NULL};
    if (!JS_IsObject(value) || JS_IsArray(value)) return;
    int kind = JS_SOUND_NONE;
    unsigned hz = 0, ms = 0;
    JSValue name = JS_GetPropertyStr(ctx, value, "name");
    const int preset = choice(ctx, name, presets);
    JS_FreeValue(ctx, name);
    if (preset > 0) {
        kind = preset;
    } else {
        JSValue type = JS_GetPropertyStr(ctx, value, "type");
        const bool is_tone = choice(ctx, type, tone_types) == 0;
        JS_FreeValue(ctx, type);
        if (is_tone) {
            JSValue frequency = JS_GetPropertyStr(ctx, value, "hz");
            JSValue length = JS_GetPropertyStr(ctx, value, "ms");
            unsigned raw_hz = 0, raw_ms = 0;
            const bool valid = read_integer(ctx, frequency, JS_SOUND_MAX_HZ, &raw_hz) &&
                               read_integer(ctx, length, JS_SOUND_MAX_MS, &raw_ms);
            JS_FreeValue(ctx, frequency);
            JS_FreeValue(ctx, length);
            if (valid && raw_hz && raw_ms) {
                kind = JS_SOUND_TONE;
                hz = raw_hz < JS_SOUND_MIN_HZ ? JS_SOUND_MIN_HZ : raw_hz;
                ms = raw_ms < JS_SOUND_MIN_MS ? JS_SOUND_MIN_MS : raw_ms;
            }
        }
    }
    JSValue sequence = JS_GetPropertyStr(ctx, value, "seq");
    unsigned seq = 0;
    const bool has_seq = read_integer(ctx, sequence, 0xffffffffu, &seq);
    JS_FreeValue(ctx, sequence);
    if (kind == JS_SOUND_NONE || !has_seq) return;
    *sound = (js_sound_t){.kind = kind, .hz = hz, .ms = ms, .seq = seq};
}

static const char *view_failure(JSContext *ctx, JSValueConst object, const js_3d_geometry_t *geometry,
                                bool has_action, js_view_t *view)
{
    static const char *const themes[] = {"mint", "paper", "pixel", "ember", NULL};
    if (!JS_IsObject(object) || JS_IsArray(object)) return "frame(now, device) must return a plain view object";
    JSValue theme = JS_GetPropertyStr(ctx, object, "theme");
    const int index = choice(ctx, theme, themes);
    JS_FreeValue(ctx, theme);
    if (index < 0) return "frame.theme must be mint, paper, pixel or ember";

    JSValue ring = JS_GetPropertyStr(ctx, object, "ring");
    double progress = -1;
    bool valid = JS_IsUndefined(ring) ||
        (JS_IsNumber(ring) && JS_ToFloat64(ctx, &progress, ring) == 0 &&
         progress >= 0 && progress <= 1000 && floor(progress) == progress);
    JS_FreeValue(ctx, ring);
    if (!valid) return "frame.ring must be an integer from 0 to 1000";

    *view = (js_view_t){.theme = index, .ring = (int)progress};
    JSValue physics = JS_GetPropertyStr(ctx, object, "physics");
    JSValue water = JS_GetPropertyStr(ctx, object, "water");
    valid = JS_IsUndefined(physics)
        ? read_physics(ctx, water, true, &view->physics)
        : JS_IsUndefined(water) && read_physics(ctx, physics, false, &view->physics);
    JS_FreeValue(ctx, physics);
    JS_FreeValue(ctx, water);
    if (!valid) return "use one physics layer: liquid fill 0 to 1000, or marbles count 1 to 16 and radius 8 to 16; omit water when using physics";

    JSValue motion = JS_GetPropertyStr(ctx, object, "motion");
    valid = JS_IsUndefined(motion) || JS_IsBool(motion);
    view->motion = JS_IsBool(motion) && JS_ToBool(ctx, motion);
    JS_FreeValue(ctx, motion);
    const JSValue mic_level = JS_GetPropertyStr(ctx, object, "micLevel");
    valid = valid && (JS_IsUndefined(mic_level) || JS_IsBool(mic_level));
    view->mic_level = JS_IsBool(mic_level) && JS_ToBool(ctx, mic_level);
    JS_FreeValue(ctx, mic_level);
    if (!valid) return "frame.motion and frame.micLevel must be booleans";

    static const char *const ambience_names[] = {"rain", NULL};
    JSValue ambience = JS_GetPropertyStr(ctx, object, "ambience");
    view->rain = choice(ctx, ambience, ambience_names) == 0;
    JS_FreeValue(ctx, ambience);

    JSValue draw = JS_GetPropertyStr(ctx, object, "draw");
    const char *draw_failure = read_draw(ctx, draw, view);
    JS_FreeValue(ctx, draw);
    if (draw_failure) return draw_failure;

    JSValue labels = JS_GetPropertyStr(ctx, object, "labels");
    const char *label_failure = read_labels(ctx, labels, view);
    JS_FreeValue(ctx, labels);
    if (label_failure) return label_failure;
    JSValue tap_region = JS_GetPropertyStr(ctx, object, "tapRegion");
    valid = read_tap_region(ctx, tap_region, &view->tap_region);
    JS_FreeValue(ctx, tap_region);
    if (!valid) return "tapRegion must be [x,y,width,height,action] with integer bounds inside the 360px screen";
    if (!has_action && view->tap_region.action[0]) return "frame tap without action callback";
    if (view->tap_region.action[0]) {
        JSValue preview = JS_GetPropertyStr(ctx, object, "previewTap");
        read_preview_tap(ctx, preview, &view->tap_region);
        JS_FreeValue(ctx, preview);
    }

    JSValue maze = JS_GetPropertyStr(ctx, object, "maze");
    const char *maze_failure = read_maze(ctx, maze, &view->maze);
    JS_FreeValue(ctx, maze);
    if (maze_failure) return maze_failure;
    if (view->maze.rows && view->physics.kind != JS_PHYSICS_NONE)
        return "use maze alone for the tilt-controlled ball; omit physics and water";

    JSValue pose = JS_GetPropertyStr(ctx, object, "scene3d");
    const char *pose_failure = read_pose(ctx, pose, geometry, &view->pose);
    JS_FreeValue(ctx, pose);
    if (pose_failure) return pose_failure;
    if (view->pose.visible && (view->maze.rows || view->physics.kind != JS_PHYSICS_NONE))
        return "frame 3D combined with maze or physics";

    JSValue sound = JS_GetPropertyStr(ctx, object, "sound");
    read_sound(ctx, sound, &view->sound);
    JS_FreeValue(ctx, sound);

    JSValue items = JS_GetPropertyStr(ctx, object, "items");
    int64_t count = 0;
    const bool has_scene = view->physics.kind != JS_PHYSICS_NONE || view->draw_count ||
        view->label_count || view->maze.rows || view->pose.visible;
    valid = (JS_IsUndefined(items) && (view->draw_count || view->label_count || view->maze.rows || view->pose.visible)) ||
        (JS_IsArray(items) && JS_GetLength(ctx, items, &count) == 0 &&
         count >= (has_scene ? 0 : 1) && count <= JS_VIEW_ITEMS);
    const char *item_failure = valid ? NULL : "frame.items must contain at most five items and at least one without a scene";
    if (!item_failure) {
        view->count = (int)count;
        for (int i = 0; !item_failure && i < count; i++) {
            JSValue item = JS_GetPropertyUint32(ctx, items, i);
            item_failure = read_item(ctx, item, &view->items[i]);
            JS_FreeValue(ctx, item);
            if (!item_failure && !has_action && view->items[i].action[0])
                item_failure = "frame item without action callback";
        }
    }
    JS_FreeValue(ctx, items);
    return item_failure;
}

static bool finish_component_call(saycraft_js_guest_t *guest, const char *failure)
{
    // The LVGL task may be preempted after the guest returns. The VM interrupt records budget enforcement.
    if (guest->interrupted) failure = "execution deadline";
    if (failure) {
        report_failure(failure);
        guest->failure = failure;
    }
    return !guest->failure;
}

static JSValue motion_object(JSContext *ctx, const js_motion_t *motion)
{
    if (!motion) return JS_NULL;
    static const char *const names[] = {"gravityX", "gravityY", "gravityZ", "gyroX", "gyroY", "gyroZ"};
    const float values[] = {motion->gravity_x, motion->gravity_y, motion->gravity_z,
                            motion->gyro_x, motion->gyro_y, motion->gyro_z};
    JSValue object = JS_NewObject(ctx);
    if (JS_IsException(object)) return object;
    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        if (JS_DefinePropertyValueStr(ctx, object, names[i], JS_NewFloat64(ctx, values[i]), JS_PROP_C_W_E) != 1) {
            JS_FreeValue(ctx, object);
            return JS_EXCEPTION;
        }
    }
    return object;
}

bool js_view_read(saycraft_js_guest_t *guest, uint32_t elapsed, const char *recorder,
                  uint32_t duration, const js_motion_t *motion, const float *mic_dbfs,
                  bool maze_won, js_view_t *view)
{
    if (!begin_component_call(guest)) return false;
    JSContext *ctx = guest->context;
    JSValue args[] = {JS_NewUint32(ctx, elapsed), JS_NewObject(ctx)};
    const JSValue sample = JS_IsException(args[1]) ? JS_EXCEPTION : motion_object(ctx, motion);
    const bool ready = !JS_IsException(sample) &&
        JS_DefinePropertyValueStr(ctx, args[1], "motion", JS_DupValue(ctx, sample), JS_PROP_C_W_E) == 1 &&
        JS_DefinePropertyValueStr(ctx, args[1], "micDbfs",
            mic_dbfs ? JS_NewFloat64(ctx, *mic_dbfs) : JS_NULL, JS_PROP_C_W_E) == 1 &&
        JS_DefinePropertyValueStr(ctx, args[1], "recorder", JS_NewString(ctx, recorder), JS_PROP_C_W_E) == 1 &&
        JS_DefinePropertyValueStr(ctx, args[1], "mazeWon", JS_NewBool(ctx, maze_won), JS_PROP_C_W_E) == 1 &&
        JS_DefinePropertyValueStr(ctx, args[1], "durationMs", JS_NewUint32(ctx, duration), JS_PROP_C_W_E) == 1;
    JS_FreeValue(ctx, sample);
    const char *failure = "frame argument allocation";
    if (ready) {
        JSValue result = JS_Call(ctx, guest->frame, JS_UNDEFINED, 2, args);
        if (JS_IsException(result))
            failure = "frame callback threw; use declared functions, a draw array, and handle null motion or micDbfs";
        else failure = view_failure(ctx, result, guest->geometry, !JS_IsUndefined(guest->action), view);
        JS_FreeValue(ctx, result);
    }
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
    const bool valid = finish_component_call(guest, failure);
    if (valid && view->sound.kind == JS_SOUND_NONE) view->sound = guest->input_sound;
    guest->input_sound = (js_sound_t){0};
    return valid;
}

static bool finish_input(saycraft_js_guest_t *guest, JSValue result, const char *callback, js_effect_t *effect)
{
    static const char *const requests[] = {
        "", "panel:wifi", "panel:cover",
        "recorder:record", "recorder:stop", "recorder:play", NULL
    };
    static const char *const legacy_sounds[] = {"sound:tap", "sound:done", NULL};
    JSContext *ctx = guest->context;
    js_sound_t sound = {0};
    read_sound(ctx, result, &sound);
    const int index = JS_IsUndefined(result) || sound.kind != JS_SOUND_NONE || choice(ctx, result, legacy_sounds) >= 0
        ? JS_EFFECT_NONE : choice(ctx, result, requests);
    const char *failure = JS_IsException(result) ? callback : index < 0 ? "input return value" : NULL;
    JS_FreeValue(ctx, result);
    if (!finish_component_call(guest, failure)) return false;
    guest->input_sound = sound;
    *effect = index;
    return true;
}

bool js_view_action(saycraft_js_guest_t *guest, uint32_t elapsed, const char *action,
                    int16_t x, int16_t y, js_effect_t *effect)
{
    if (JS_IsUndefined(guest->action) || !begin_component_call(guest)) return false;
    JSContext *ctx = guest->context;
    JSValue args[] = {JS_NewString(ctx, action), JS_NewUint32(ctx, elapsed), JS_NewInt32(ctx, x), JS_NewInt32(ctx, y)};
    JSValue result = JS_IsException(args[0]) ? JS_EXCEPTION : JS_Call(ctx, guest->action, JS_UNDEFINED, 4, args);
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
    return finish_input(guest, result, "action callback", effect);
}

bool js_view_has_gesture(const saycraft_js_guest_t *guest)
{
    return !JS_IsUndefined(guest->gesture);
}

static bool flight_screen(const js_view_t *view, const char *action)
{
    const js_box_t box = view->tap_region.box;
    return view->draw_count > 1 && !strcmp(view->tap_region.action, action) &&
        box.x == 0 && box.y == 0 && box.w == 360 && box.h == 360;
}

static bool preview_flight(saycraft_js_guest_t *guest, js_view_t *view)
{
    if (!flight_screen(view, "start")) return false;
    js_effect_t effect;
    if (!js_view_action(guest, 100, "start", 180, 180, &effect) || effect != JS_EFFECT_NONE ||
        !js_view_read(guest, 110, "idle", 0, NULL, NULL, false, view) ||
        !flight_screen(view, "play")) return false;

    js_draw_t first[JS_DRAW_LIMIT];
    const uint8_t count = view->draw_count;
    memcpy(first, view->draw, count * sizeof(first[0]));
    if (!js_view_read(guest, 275, "idle", 0, NULL, NULL, false, view) ||
        !flight_screen(view, "play")) return false;
    const uint8_t shared = count < view->draw_count ? count : view->draw_count;
    for (uint8_t i = 0; i < shared; i++) {
        if (first[i].kind == view->draw[i].kind &&
            (first[i].p[0] != view->draw[i].p[0] || first[i].p[1] != view->draw[i].p[1])) {
            return js_view_action(guest, 300, "play", 180, 180, &effect) &&
                js_view_read(guest, 310, "idle", 0, NULL, NULL, false, view);
        }
    }
    return false;
}

static saycraft_js_guest_t *open_checked(const char *source, js_view_t *initial, const char **failure,
                                         bool flight_first_tap)
{
    const char *diagnostic;
    if (!failure) failure = &diagnostic;
    for (unsigned run = 0; run < 2; run++) {
        saycraft_js_guest_t *guest = open_guest(source, failure);
        if (!guest) return NULL;
        if (!js_view_read(guest, 0, "idle", 0, NULL, NULL, false, initial)) {
            *failure = guest->failure;
            saycraft_js_guest_close(guest);
            return NULL;
        }
        if (run) return guest;

        if (flight_first_tap) {
            const bool valid = preview_flight(guest, initial);
            if (!valid) *failure = guest->failure ? guest->failure :
                "tap-to-fly needs a drawn bird and moving gameplay after the first full-screen start tap; "
                "use saycraftArcade.ready and apply the upward impulse in action('start', now)";
            saycraft_js_guest_close(guest);
            if (!valid) return NULL;
            continue;
        }

        const char *action = initial->tap_region.action;
        const bool arcade_start = !strcmp(action, "start");
        js_box_t target = initial->tap_region.box;
        for (int i = 0; !*action && i < initial->count; i++) {
            action = initial->items[i].action;
            if (*action) {
                js_box_t boxes[JS_VIEW_ITEMS];
                js_view_layout(initial, boxes);
                target = boxes[i];
            }
        }
        if (!*action) return guest;

        js_effect_t preview;
        bool valid = js_view_action(guest, 100, action, target.x + target.w / 2, target.y + target.h / 2, &preview) &&
            js_view_read(guest, 110, "idle", 0, NULL, NULL, false, initial) &&
            js_view_read(guest, 275, "idle", 0, NULL, NULL, false, initial) &&
            js_view_read(guest, 675, "idle", 0, NULL, NULL, false, initial);
        if (valid && arcade_start && preview == JS_EFFECT_NONE && !strcmp(initial->tap_region.action, "play")) {
            const js_tap_region_t *play = &initial->tap_region;
            const int16_t x = play->has_preview ? play->preview_x : play->box.x + play->box.w / 2;
            const int16_t y = play->has_preview ? play->preview_y : play->box.y + play->box.h / 2;
            valid = js_view_action(guest, 700, "play", x, y, &preview) &&
                js_view_read(guest, 710, "idle", 0, NULL, NULL, false, initial) &&
                js_view_read(guest, 1275, "idle", 0, NULL, NULL, false, initial);
        }
        if (!valid) *failure = guest->failure ? guest->failure : "primary tap action is unavailable";
        saycraft_js_guest_close(guest);
        if (!valid) return NULL;
    }
    return NULL;
}

saycraft_js_guest_t *js_view_open_checked(const char *source, js_view_t *initial, const char **failure)
{
    return open_checked(source, initial, failure, false);
}

saycraft_js_guest_t *js_view_open_flight(const char *source, js_view_t *initial, const char **failure)
{
    return open_checked(source, initial, failure, true);
}

bool js_view_gesture(saycraft_js_guest_t *guest, uint32_t elapsed, js_touch_result_t swipe,
                     int16_t x, int16_t y, js_effect_t *effect)
{
    const char *name;
    switch (swipe) {
    case JS_SWIPE_LEFT: name = "swipe_left"; break;
    case JS_SWIPE_RIGHT: name = "swipe_right"; break;
    case JS_SWIPE_UP: name = guest->geometry ? "swipe_up" : NULL; break;
    case JS_SWIPE_DOWN: name = guest->geometry ? "swipe_down" : NULL; break;
    case JS_TOUCH_NONE:
    case JS_TOUCH_TAP: name = NULL; break;
    default: name = NULL; break;
    }
    if (!js_view_has_gesture(guest) || !name) {
        *effect = JS_EFFECT_NONE;
        return true;
    }
    if (!begin_component_call(guest)) return false;
    JSContext *ctx = guest->context;
    JSValue args[] = {JS_NewString(ctx, name),
                      JS_NewInt32(ctx, x), JS_NewInt32(ctx, y), JS_NewUint32(ctx, elapsed)};
    JSValue result = JS_IsException(args[0]) ? JS_EXCEPTION : JS_Call(ctx, guest->gesture, JS_UNDEFINED, 4, args);
    for (unsigned i = 0; i < sizeof(args) / sizeof(args[0]); i++) JS_FreeValue(ctx, args[i]);
    return finish_input(guest, result, "gesture callback", effect);
}
