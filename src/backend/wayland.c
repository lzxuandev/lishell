#include "wayland.h"

#include <string.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    struct wayland *wayland = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        wayland->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        wayland->shared_memory = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0) {
        wayland->cursor_manager = wl_registry_bind(registry, name, &wp_cursor_shape_manager_v1_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        wayland->seat = wl_registry_bind(registry, name, &wl_seat_interface, version < 5 ? version : 5);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        wayland->layer_shell =
            wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        wayland->fractional_scale_manager =
            wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        wayland->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
        wayland->workspace_manager = wl_registry_bind(registry, name, &ext_workspace_manager_v1_interface, 1);
    }
}

static void on_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {

    .global = on_global,
    .global_remove = on_global_remove,
};

void wayland_init(struct wayland *wayland)
{
    *wayland = (struct wayland){.display = wl_display_connect(NULL)};
    if (!wayland->display) return;
    wayland->registry = wl_display_get_registry(wayland->display);

    wl_registry_add_listener(wayland->registry, &registry_listener, wayland);
    wl_display_roundtrip(wayland->display);
}

void wayland_update(struct wayland *wayland)
{
    wl_display_dispatch(wayland->display);
}

void wayland_destroy(struct wayland *wayland)
{
    if (wayland->workspace_manager) ext_workspace_manager_v1_destroy(wayland->workspace_manager);

    if (wayland->viewporter) wp_viewporter_destroy(wayland->viewporter);
    if (wayland->fractional_scale_manager) wp_fractional_scale_manager_v1_destroy(wayland->fractional_scale_manager);

    if (wayland->layer_shell) zwlr_layer_shell_v1_destroy(wayland->layer_shell);

    if (wayland->cursor_manager) wp_cursor_shape_manager_v1_destroy(wayland->cursor_manager);

    if (wl_seat_get_version(wayland->seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
        wl_seat_release(wayland->seat);
    else
        wl_seat_destroy(wayland->seat);
    wl_shm_destroy(wayland->shared_memory);
    wl_compositor_destroy(wayland->compositor);
    wl_registry_destroy(wayland->registry);
    wl_display_disconnect(wayland->display);

    *wayland = (struct wayland){0};
}
