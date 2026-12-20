#ifndef WAYLAND_H
#define WAYLAND_H

#include <stdint.h>

struct wayland
{
    struct wl_display *display;
    struct wl_registry *registry;

    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct wl_compositor *compositor;
    struct wl_shm *shared_memory;
    struct wl_seat *seat;

    struct zwlr_layer_shell_v1 *layer_shell;

    struct wp_fractional_scale_manager_v1 *fractional_scale_manager;
    struct wp_viewporter *viewporter;

    struct ext_workspace_manager_v1 *workspace_manager;
};

void wayland_init(struct wayland *wayland);
void wayland_update(struct wayland *wayland);
void wayland_destroy(struct wayland *wayland);

#endif
