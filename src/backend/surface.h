#ifndef SURFACE_H
#define SURFACE_H

#include <stdbool.h>
#include <stdint.h>

#include "buffer.h"

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

struct wayland;

enum surface_keyboard
{
    KEYBOARD_NONE,
    KEYBOARD_EXCLUSIVE,
    KEYBOARD_ON_DEMAND
};

struct surface
{
    struct wayland *wayland;
    struct wl_surface *wl_surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct ext_session_lock_surface_v1 *lock_surface;

    struct wp_fractional_scale_v1 *fractional_scale;
    struct wp_viewport *viewport;

    uint32_t width;
    uint32_t height;
    uint32_t scale;

    struct buffer buffers[2];

    enum surface_keyboard keyboard;
    bool configured;
    bool closed;

    bool need_redraw;

    bool need_frame;
    struct wl_callback *frame_callback;

    void *data;

    void (*on_frame)(struct surface *surface, uint32_t time);
    void (*on_draw)(struct surface *surface, cairo_t *painter);
};

void surface_init(struct surface *surface, struct wayland *wayland, enum zwlr_layer_shell_v1_layer layer);
void surface_init_named(struct surface *surface, struct wayland *wayland, enum zwlr_layer_shell_v1_layer layer,
                        const char *name);
void surface_init_lock(struct surface *surface, struct wayland *wayland, struct ext_session_lock_v1 *lock,
                       struct wl_output *output);
void surface_update(struct surface *surface);
void surface_destroy(struct surface *surface);

void surface_set_listener(struct surface *surface, void (*frame)(struct surface *, uint32_t),
                          void (*draw)(struct surface *, cairo_t *), void *data);
/* Request animation time for the next commit, from on_draw. */
void surface_reframe(struct surface *surface);

void surface_set_keyboard(struct surface *surface, enum surface_keyboard mode);
void surface_set_size(struct surface *surface, uint32_t width, uint32_t height);
void surface_set_anchor(struct surface *surface, uint32_t anchor);
void surface_set_margin(struct surface *surface, int top, int right, int bottom, int left);
void surface_set_exclusive_zone(struct surface *surface, int zone);
void surface_set_mouse_region(struct surface *surface, int x, int y, int width, int height, int radius);

#endif
