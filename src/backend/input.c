#include "input.h"
#include "cursor-shape-v1-client-protocol.h"

#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

static void on_motion(void *data, struct wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y)
{
    input_update(data, wl_fixed_to_double(x), wl_fixed_to_double(y));
}

static void on_enter(void *data, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *surface, wl_fixed_t x,
                     wl_fixed_t y)
{
    struct input *self = data;
    self->pointer_surface = surface;
    self->enter_serial = serial;
    self->cursor_shape = 0;
    input_set_hand_cursor(self, false);
    on_motion(self, pointer, 0, x, y);
}

static void on_leave(void *data, struct wl_pointer *, uint32_t, struct wl_surface *surface)
{
    struct input *self = data;
    if (self->pointer_surface != surface) return;
    self->pointer_surface = NULL;
    self->distance = 0;
    self->steps = 0;
    self->listener->leave(self->data);
}

static void on_button(void *data, struct wl_pointer *, uint32_t, uint32_t, uint32_t button, uint32_t state)
{
    struct input *self = data;
    self->listener->button(self->data, button, state);
}

static void on_pointer_frame(void *data, struct wl_pointer *)
{
    struct input *self = data;
    double delta = self->steps ? self->steps : self->distance;
    if (delta) self->listener->scroll(self->data, delta, self->steps != 0);
    self->distance = 0;
    self->steps = 0;
}

static void on_axis(void *data, struct wl_pointer *pointer, uint32_t, uint32_t, wl_fixed_t value)
{
    struct input *self = data;
    self->distance += wl_fixed_to_double(value);
    if (wl_pointer_get_version(pointer) < WL_POINTER_FRAME_SINCE_VERSION) on_pointer_frame(self, pointer);
}

static void on_axis_discrete(void *data, struct wl_pointer *, uint32_t, int32_t steps)
{
    struct input *self = data;
    self->steps += steps;
}

static void on_axis_source(void *, struct wl_pointer *, uint32_t)
{
}
static void on_axis_stop(void *, struct wl_pointer *, uint32_t, uint32_t)
{
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = on_enter,
    .leave = on_leave,
    .motion = on_motion,
    .button = on_button,
    .axis = on_axis,
    .frame = on_pointer_frame,
    .axis_discrete = on_axis_discrete,
    .axis_source = on_axis_source,
    .axis_stop = on_axis_stop,
};

static void release_pointer(struct input *self)
{
    if (self->cursor) wp_cursor_shape_device_v1_destroy(self->cursor);
    if (wl_pointer_get_version(self->pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
        wl_pointer_release(self->pointer);
    else
        wl_pointer_destroy(self->pointer);
    self->cursor = NULL;
    self->pointer = NULL;
}

static void on_keymap(void *data, struct wl_keyboard *, uint32_t format, int fd, uint32_t size)
{
    struct input *self = data;
    xkb_state_unref(self->keys);
    self->keys = NULL;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size) {
        char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
            struct xkb_keymap *keymap = xkb_keymap_new_from_buffer(context, map, size - 1, XKB_KEYMAP_FORMAT_TEXT_V1,
                                                                   XKB_KEYMAP_COMPILE_NO_FLAGS);
            if (keymap) self->keys = xkb_state_new(keymap);
            xkb_keymap_unref(keymap);
            xkb_context_unref(context);
            munmap(map, size);
        }
    }
    close(fd);
}

static void on_key(void *data, struct wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state)
{
    struct input *self = data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !self->keys) return;
    char text[64] = {0};
    xkb_state_key_get_utf8(self->keys, key + 8, text, sizeof(text));
    self->listener->key(self->data, xkb_state_key_get_one_sym(self->keys, key + 8), text);
    explicit_bzero(text, sizeof(text));
}

static void on_modifiers(void *data, struct wl_keyboard *, uint32_t, uint32_t depressed, uint32_t latched,
                         uint32_t locked, uint32_t group)
{
    struct input *self = data;
    if (self->keys) xkb_state_update_mask(self->keys, depressed, latched, locked, 0, 0, group);
}

static void on_keyboard_enter(void *, struct wl_keyboard *, uint32_t, struct wl_surface *, struct wl_array *)
{
}
static void on_keyboard_leave(void *, struct wl_keyboard *, uint32_t, struct wl_surface *)
{
}
static void on_repeat_info(void *, struct wl_keyboard *, int32_t, int32_t)
{
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = on_keymap,
    .enter = on_keyboard_enter,
    .leave = on_keyboard_leave,
    .key = on_key,
    .modifiers = on_modifiers,
    .repeat_info = on_repeat_info,
};

static void release_keyboard(struct input *self)
{
    if (wl_keyboard_get_version(self->keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
        wl_keyboard_release(self->keyboard);
    else
        wl_keyboard_destroy(self->keyboard);
    self->keyboard = NULL;
    xkb_state_unref(self->keys);
    self->keys = NULL;
}

static void on_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    struct input *self = data;
    if (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) {
        if (!self->keyboard) {
            self->keyboard = wl_seat_get_keyboard(seat);
            wl_keyboard_add_listener(self->keyboard, &keyboard_listener, self);
        }
    } else if (self->keyboard)
        release_keyboard(self);
    if (!(capabilities & WL_SEAT_CAPABILITY_POINTER)) {
        if (self->pointer_surface) on_leave(self, self->pointer, 0, self->pointer_surface);
        if (self->pointer) release_pointer(self);
        return;
    }
    if (self->pointer) return;
    self->pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(self->pointer, &pointer_listener, self);
    if (self->cursor_manager)
        self->cursor = wp_cursor_shape_manager_v1_get_pointer(self->cursor_manager, self->pointer);
}

static void on_seat_name(void *, struct wl_seat *, const char *)
{
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = on_capabilities,
    .name = on_seat_name,
};

void input_init(struct input *self, struct wl_seat *seat, struct wp_cursor_shape_manager_v1 *manager)
{
    *self = (struct input){.cursor_manager = manager};
    wl_seat_add_listener(seat, &seat_listener, self);
}

void input_update(struct input *self, double x, double y)
{
    self->listener->motion(self->data, x, y);
}

void input_destroy(struct input *self)
{
    if (self->pointer) release_pointer(self);
    if (self->keyboard) release_keyboard(self);
    *self = (struct input){0};
}

void input_set_listener(struct input *self, const struct input_listener *listener, void *data)
{
    self->listener = listener;
    self->data = data;
}

void input_set_hand_cursor(struct input *self, bool hand)
{
    uint32_t shape = hand ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    if (!self->cursor || !self->pointer_surface || self->cursor_shape == shape) return;
    wp_cursor_shape_device_v1_set_shape(self->cursor, self->enter_serial, shape);
    self->cursor_shape = shape;
}

bool input_get_shortcut_modifier(const struct input *self)
{
    return xkb_state_mod_name_is_active(self->keys, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 ||
           xkb_state_mod_name_is_active(self->keys, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0 ||
           xkb_state_mod_name_is_active(self->keys, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0;
}

struct wl_surface *input_get_surface(const struct input *self)
{
    return self->pointer_surface;
}
