#include "surface.h"
#include "wayland.h"

#include <math.h>

static void on_preferred_scale(void *data, struct wp_fractional_scale_v1 *, uint32_t scale)
{
    struct surface *surface = data;
    if (surface->scale == scale) return;
    surface->scale = scale;
    surface_update(surface);
}

static const struct wp_fractional_scale_v1_listener scale_listener = {
    .preferred_scale = on_preferred_scale,
};

static void on_configure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t width,
                         uint32_t height)
{
    struct surface *surface = data;
    zwlr_layer_surface_v1_ack_configure(layer, serial);
    if (width) surface->width = width;
    if (height) surface->height = height;
    surface->configured = true;
    surface_update(surface);
}

static void on_closed(void *data, struct zwlr_layer_surface_v1 *)
{
    struct surface *surface = data;
    surface->closed = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = on_configure,
    .closed = on_closed,
};

static void on_frame_done(void *data, struct wl_callback *callback, uint32_t time)
{
    struct surface *surface = data;
    wl_callback_destroy(callback);
    surface->frame_callback = NULL;
    if (surface->closed) return;

    if (surface->need_frame) {
        surface->need_frame = false;
        surface->on_frame(surface, time);
    }
    if (surface->need_redraw) surface_update(surface);
}

static const struct wl_callback_listener frame_listener = {.done = on_frame_done};

static void on_available(void *data)
{
    struct surface *surface = data;
    if (surface->need_redraw) surface_update(surface);
}

static void init_surface(struct surface *surface, struct wayland *wayland)
{
    *surface = (struct surface){.wayland = wayland, .scale = 120};
    surface->wl_surface = wl_compositor_create_surface(wayland->compositor);

    if (wayland->fractional_scale_manager && wayland->viewporter) {
        surface->fractional_scale =
            wp_fractional_scale_manager_v1_get_fractional_scale(wayland->fractional_scale_manager, surface->wl_surface);
        surface->viewport = wp_viewporter_get_viewport(wayland->viewporter, surface->wl_surface);
        wp_fractional_scale_v1_add_listener(surface->fractional_scale, &scale_listener, surface);
    }
}

void surface_init(struct surface *surface, struct wayland *wayland, enum zwlr_layer_shell_v1_layer layer)
{
    surface_init_named(surface, wayland, layer, "lishell");
}

void surface_init_named(struct surface *surface, struct wayland *wayland, enum zwlr_layer_shell_v1_layer layer,
                        const char *name)
{
    init_surface(surface, wayland);
    surface->layer_surface =
        zwlr_layer_shell_v1_get_layer_surface(wayland->layer_shell, surface->wl_surface, NULL, layer, name);
    zwlr_layer_surface_v1_add_listener(surface->layer_surface, &layer_listener, surface);
}

static void on_lock_configure(void *data, struct ext_session_lock_surface_v1 *role, uint32_t serial, uint32_t width,
                              uint32_t height)
{
    struct surface *surface = data;
    ext_session_lock_surface_v1_ack_configure(role, serial);
    surface->width = width;
    surface->height = height;
    surface->configured = true;
    surface_update(surface);
}

void surface_init_lock(struct surface *surface, struct wayland *wayland, struct ext_session_lock_v1 *lock,
                       struct wl_output *output)
{
    static const struct ext_session_lock_surface_v1_listener listener = {.configure = on_lock_configure};
    init_surface(surface, wayland);
    surface->lock_surface = ext_session_lock_v1_get_lock_surface(lock, surface->wl_surface, output);
    ext_session_lock_surface_v1_add_listener(surface->lock_surface, &listener, surface);
}

void surface_update(struct surface *surface)
{
    surface->need_redraw = true;
    if (!surface->configured || surface->closed || surface->frame_callback) return;

    struct buffer *buffer = &surface->buffers[0];
    if (buffer->busy) buffer = &surface->buffers[1];
    if (buffer->busy) return;

    uint64_t width = ((uint64_t)surface->width * surface->scale + 60) / 120;
    uint64_t height = ((uint64_t)surface->height * surface->scale + 60) / 120;
    if (buffer->width != (int)width || buffer->height != (int)height) {
        if (buffer->wl_buffer) buffer_destroy(buffer);
        buffer_init(buffer, surface->wayland->shared_memory, width, height);
        buffer_set_listener(buffer, on_available, surface);
    }

    cairo_t *painter = buffer->painter;
    cairo_save(painter);
    cairo_new_path(painter);
    cairo_set_operator(painter, CAIRO_OPERATOR_CLEAR);
    cairo_paint(painter);
    cairo_set_operator(painter, CAIRO_OPERATOR_OVER);
    cairo_scale(painter, (double)width / surface->width, (double)height / surface->height);
    surface->on_draw(surface, painter);
    cairo_restore(painter);

    if (surface->viewport) {
        wp_viewport_set_destination(surface->viewport, surface->width, surface->height);
    }
    surface->frame_callback = wl_surface_frame(surface->wl_surface);
    wl_callback_add_listener(surface->frame_callback, &frame_listener, surface);
    buffer_update(buffer, surface->wl_surface);
    wl_surface_damage(surface->wl_surface, 0, 0, surface->width, surface->height);
    surface->need_redraw = false;
    wl_surface_commit(surface->wl_surface);
}

void surface_destroy(struct surface *surface)
{
    if (surface->frame_callback) wl_callback_destroy(surface->frame_callback);
    for (int i = 0; i < 2; i++) {
        if (surface->buffers[i].wl_buffer) buffer_destroy(&surface->buffers[i]);
    }
    if (surface->layer_surface) zwlr_layer_surface_v1_destroy(surface->layer_surface);
    if (surface->lock_surface) ext_session_lock_surface_v1_destroy(surface->lock_surface);
    if (surface->viewport) wp_viewport_destroy(surface->viewport);
    if (surface->fractional_scale) wp_fractional_scale_v1_destroy(surface->fractional_scale);
    wl_surface_destroy(surface->wl_surface);
    *surface = (struct surface){0};
}

void surface_reframe(struct surface *surface)
{
    surface->need_frame = true;
}

void surface_set_keyboard(struct surface *surface, enum surface_keyboard mode)
{
    if (mode == KEYBOARD_ON_DEMAND && zwlr_layer_surface_v1_get_version(surface->layer_surface) <
                                          ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND_SINCE_VERSION)
        mode = KEYBOARD_NONE;
    if (surface->keyboard == mode) return;
    surface->keyboard = mode;
    zwlr_layer_surface_v1_set_keyboard_interactivity(surface->layer_surface, mode);
    // Release focus without waiting for the next animation frame.
    if (mode == KEYBOARD_NONE) wl_surface_commit(surface->wl_surface);
}

void surface_set_size(struct surface *surface, uint32_t width, uint32_t height)
{
    surface->width = width;
    surface->height = height;
    zwlr_layer_surface_v1_set_size(surface->layer_surface, width, height);
}

void surface_set_anchor(struct surface *surface, uint32_t anchor)
{
    zwlr_layer_surface_v1_set_anchor(surface->layer_surface, anchor);
}

void surface_set_margin(struct surface *surface, int top, int right, int bottom, int left)
{
    zwlr_layer_surface_v1_set_margin(surface->layer_surface, top, right, bottom, left);
}

void surface_set_exclusive_zone(struct surface *surface, int zone)
{
    zwlr_layer_surface_v1_set_exclusive_zone(surface->layer_surface, zone);
}

void surface_set_mouse_region(struct surface *surface, int x, int y, int width, int height, int radius)
{
    struct wl_region *region = wl_compositor_create_region(surface->wayland->compositor);
    radius = fmax(0, fmin(radius, fmin(width, height) / 2));
    if (height > 2 * radius) wl_region_add(region, x, y + radius, width, height - 2 * radius);
    for (int row = 0; row < radius; row++) {
        double dy = radius - row - 0.5;
        int inset = lround(radius - sqrt((double)radius * radius - dy * dy));
        wl_region_add(region, x + inset, y + row, width - 2 * inset, 1);
        wl_region_add(region, x + inset, y + height - row - 1, width - 2 * inset, 1);
    }
    wl_surface_set_input_region(surface->wl_surface, region);
    wl_region_destroy(region);
}

void surface_set_listener(struct surface *surface, void (*frame)(struct surface *, uint32_t),
                          void (*draw)(struct surface *, cairo_t *), void *data)
{
    surface->on_frame = frame;
    surface->on_draw = draw;
    surface->data = data;
}
