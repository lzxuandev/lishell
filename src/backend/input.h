#ifndef INPUT_H
#define INPUT_H

#include <stdbool.h>
#include <wayland-client.h>

struct input_listener
{
    void (*motion)(void *data, double x, double y);
    void (*leave)(void *data);
    void (*button)(void *data, uint32_t button, uint32_t state);
    void (*scroll)(void *data, double delta, bool discrete);
    void (*key)(void *data, uint32_t sym, const char *text);
};

struct input
{
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct xkb_state *keys;
    double distance;
    int32_t steps;
    struct wl_surface *pointer_surface;
    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct wp_cursor_shape_device_v1 *cursor;
    uint32_t enter_serial;
    uint32_t cursor_shape;
    const struct input_listener *listener;
    void *data;
};

void input_init(struct input *self, struct wl_seat *seat, struct wp_cursor_shape_manager_v1 *manager);
void input_update(struct input *self, double x, double y);
void input_destroy(struct input *self);

void input_set_listener(struct input *self, const struct input_listener *listener, void *data);
void input_set_hand_cursor(struct input *self, bool hand);
bool input_get_shortcut_modifier(const struct input *self);
struct wl_surface *input_get_surface(const struct input *self);

#endif
