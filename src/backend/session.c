#include "session.h"
#include "wayland.h"

#include <stdlib.h>
#include <string.h>

struct lock_output
{
    struct session *session;
    struct wl_output *output;
    struct surface surface;
    struct wl_list link;
    uint32_t id;
    char *name;
};

static void draw(struct surface *surface, cairo_t *cr)
{
    struct lock_output *output = surface->data;
    struct session *self = output->session;
    if (self->draw(self->data, cr, output->name, surface->width, surface->height)) surface_reframe(surface);
}

static void on_frame(struct surface *surface, uint32_t)
{
    surface_update(surface);
}

static void create_surface(struct lock_output *output)
{
    struct session *self = output->session;
    surface_init_lock(&output->surface, self->wayland, self->lock, output->output);
    surface_set_listener(&output->surface, on_frame, draw, output);
}

static void remove_output(struct lock_output *output)
{
    wl_list_remove(&output->link);
    if (output->surface.wl_surface) surface_destroy(&output->surface);
    if (wl_output_get_version(output->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
        wl_output_release(output->output);
    else
        wl_output_destroy(output->output);
    free(output->name);
    free(output);
}

static void on_name(void *data, struct wl_output *, const char *name)
{
    struct lock_output *output = data;
    free(output->name);
    output->name = strdup(name);
    if (output->surface.configured) surface_update(&output->surface);
}

static void geometry(void *, struct wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *,
                     const char *, int32_t)
{
}
static void mode(void *, struct wl_output *, uint32_t, int32_t, int32_t, int32_t)
{
}
static void done(void *, struct wl_output *)
{
}
static void scale(void *, struct wl_output *, int32_t)
{
}
static void description(void *, struct wl_output *, const char *)
{
}
static const struct wl_output_listener output_listener = {
    .geometry = geometry,
    .mode = mode,
    .done = done,
    .scale = scale,
    .name = on_name,
    .description = description,
};

static void global(void *data, struct wl_registry *registry, uint32_t id, const char *interface, uint32_t version)
{
    struct session *self = data;
    if (!strcmp(interface, ext_session_lock_manager_v1_interface.name)) {
        self->manager = wl_registry_bind(registry, id, &ext_session_lock_manager_v1_interface, 1);
    } else if (!strcmp(interface, wl_output_interface.name)) {
        struct lock_output *output = calloc(1, sizeof(*output));
        output->id = id;
        output->session = self;
        output->output = wl_registry_bind(registry, id, &wl_output_interface, version < 4 ? version : 4);
        wl_output_add_listener(output->output, &output_listener, output);
        wl_list_insert(&self->outputs, &output->link);
        if (self->lock) create_surface(output);
    }
}

static void global_remove(void *data, struct wl_registry *, uint32_t id)
{
    struct session *self = data;
    struct lock_output *output;
    wl_list_for_each (output, &self->outputs, link) {
        if (output->id == id) {
            remove_output(output);
            return;
        }
    }
}

static void locked(void *data, struct ext_session_lock_v1 *)
{
    struct session *self = data;
    self->locked = true;
}

static void finished(void *data, struct ext_session_lock_v1 *)
{
    struct session *self = data;
    self->finished = true;
    event_stop(self->event);
}

bool session_init(struct session *self, struct wayland *wayland, struct event *event,
                  bool (*draw_frame)(void *, cairo_t *, const char *, int, int), void *data)
{
    static const struct wl_registry_listener registry_listener = {.global = global, .global_remove = global_remove};
    static const struct ext_session_lock_v1_listener listener = {.locked = locked, .finished = finished};
    *self = (struct session){.wayland = wayland, .event = event, .draw = draw_frame, .data = data};
    wl_list_init(&self->outputs);
    self->registry = wl_display_get_registry(wayland->display);
    wl_registry_add_listener(self->registry, &registry_listener, self);
    if (wl_display_roundtrip(wayland->display) < 0 || !self->manager) return false;
    self->lock = ext_session_lock_manager_v1_lock(self->manager);
    ext_session_lock_v1_add_listener(self->lock, &listener, self);
    struct lock_output *output;
    wl_list_for_each (output, &self->outputs, link) create_surface(output);
    return true;
}

void session_update(struct session *self)
{
    struct lock_output *output;
    wl_list_for_each (output, &self->outputs, link) surface_update(&output->surface);
}

void session_destroy(struct session *self)
{
    struct lock_output *output, *next;
    wl_list_for_each_safe (output, next, &self->outputs, link) remove_output(output);
    if (self->lock && !self->locked) ext_session_lock_v1_destroy(self->lock);
    if (self->manager) ext_session_lock_manager_v1_destroy(self->manager);
    wl_registry_destroy(self->registry);
    *self = (struct session){0};
}

bool session_unlock(struct session *self)
{
    if (!self->locked) return false;
    ext_session_lock_v1_unlock_and_destroy(self->lock);
    self->lock = NULL;
    // Do not disconnect until the compositor has processed the unlock request.
    return wl_display_roundtrip(self->wayland->display) >= 0;
}
