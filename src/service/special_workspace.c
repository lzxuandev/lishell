#include "special_workspace.h"
#include "backend/surface.h"
#include "backend/wayland.h"

#include <errno.h>
#include <json-c/json.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

struct output
{
    struct wl_list link;
    struct special_workspace *owner;
    struct wl_output *handle;
    uint32_t id;
    char *name;
    bool entered;
};

static void update(struct special_workspace *self)
{
    // A missing surface enter is not evidence that a special workspace is open.
    bool active = false;
    bool single = wl_list_length(&self->outputs) == 1;
    struct output *output;
    wl_list_for_each (output, &self->outputs, link) {
        if ((!single && !output->entered) || !output->name) continue;
        active = self->socket.fd >= 0 && g_hash_table_lookup(self->monitors, output->name);
        break;
    }
    if (active == self->active) return;
    self->active = active;
    self->changed(self->data, active);
}

static void enter(void *data, struct wl_surface *, struct wl_output *handle)
{
    struct special_workspace *self = data;
    struct output *output;
    wl_list_for_each (output, &self->outputs, link) {
        if (output->handle == handle) output->entered = true;
    }
    update(self);
}

static void leave(void *data, struct wl_surface *, struct wl_output *handle)
{
    struct special_workspace *self = data;
    struct output *output;
    wl_list_for_each (output, &self->outputs, link) {
        if (output->handle == handle) output->entered = false;
    }
    update(self);
}

static void name(void *data, struct wl_output *, const char *value)
{
    struct output *output = data;
    g_free(output->name);
    output->name = g_strdup(value);
    update(output->owner);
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

static void global(void *data, struct wl_registry *registry, uint32_t id, const char *interface, uint32_t version)
{
    static const struct wl_output_listener listener = {
        .geometry = geometry,
        .mode = mode,
        .done = done,
        .scale = scale,
        .name = name,
        .description = description,
    };
    if (strcmp(interface, wl_output_interface.name) || version < 4) return;
    struct special_workspace *self = data;
    struct output *output = g_new0(struct output, 1);
    output->owner = self;
    output->id = id;
    output->handle = wl_registry_bind(registry, id, &wl_output_interface, 4);
    wl_output_add_listener(output->handle, &listener, output);
    wl_list_insert(&self->outputs, &output->link);
}

static void remove_output(struct output *output)
{
    wl_list_remove(&output->link);
    wl_output_release(output->handle);
    g_free(output->name);
    g_free(output);
}

static void global_remove(void *data, struct wl_registry *, uint32_t id)
{
    struct special_workspace *self = data;
    struct output *output;
    wl_list_for_each (output, &self->outputs, link) {
        if (output->id != id) continue;
        remove_output(output);
        update(self);
        return;
    }
}

static void *query(void *)
{
    char *result = NULL;
    g_spawn_command_line_sync("hyprctl -j monitors", &result, NULL, NULL, NULL);
    return result;
}

static void on_snapshot(void *data, void *result)
{
    struct special_workspace *self = data;
    // An event during the query can make its result stale. Read again before applying it.
    if (self->refresh_pending && self->socket.fd >= 0) {
        self->refresh_pending = false;
        g_free(result);
        load_job_init(&self->snapshot, self->event, query, NULL, on_snapshot, self);
        return;
    }
    json_object *list = result ? json_tokener_parse(result) : NULL;
    g_free(result);
    if (json_object_is_type(list, json_type_array)) {
        g_hash_table_remove_all(self->monitors);
        for (size_t i = 0; i < json_object_array_length(list); i++) {
            json_object *item = json_object_array_get_idx(list, i);
            const char *monitor = json_object_get_string(json_object_object_get(item, "name"));
            json_object *special = json_object_object_get(item, "specialWorkspace");
            const char *workspace = json_object_get_string(json_object_object_get(special, "name"));
            if (monitor && workspace && *workspace)
                g_hash_table_insert(self->monitors, g_strdup(monitor), GINT_TO_POINTER(true));
        }
    }
    json_object_put(list);
    update(self);
}

static void on_line(struct special_workspace *self)
{
    // Hyprland can return to a regular workspace without a matching legacy close event.
    if (g_str_has_prefix(self->line, "activespecial>>") || g_str_has_prefix(self->line, "activespecialv2>>") ||
        ((self->active || self->snapshot.thread) && g_str_has_prefix(self->line, "workspace>>")))
        self->refresh_pending = true;

    const char *prefix = "activespecial>>";
    if (g_str_has_prefix(self->line, "monitorremoved>>")) {
        g_hash_table_remove(self->monitors, self->line + strlen("monitorremoved>>"));
    } else if (g_str_has_prefix(self->line, prefix)) {
        char *workspace = self->line + strlen(prefix);
        char *comma = strrchr(workspace, ',');
        if (!comma || !comma[1]) return;
        g_hash_table_replace(self->monitors, g_strdup(comma + 1), GINT_TO_POINTER(comma != workspace));
    }
}

static void disconnect_socket(struct special_workspace *self)
{
    event_remove(self->event, &self->socket);
    close(self->socket.fd);
    self->socket.fd = -1;
}

static void on_socket(uint32_t, void *data)
{
    struct special_workspace *self = data;
    char buf[4096];
    for (;;) {
        ssize_t n = read(self->socket.fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) break;
        if (n <= 0) {
            disconnect_socket(self);
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                if (self->length < sizeof(self->line)) {
                    self->line[self->length] = 0;
                    on_line(self);
                }
                self->length = 0;
            } else if (self->length < sizeof(self->line)) {
                self->line[self->length++] = buf[i];
            }
        }
    }
    update(self);
    if (self->refresh_pending && !self->snapshot.thread && self->socket.fd >= 0) {
        self->refresh_pending = false;
        load_job_init(&self->snapshot, self->event, query, NULL, on_snapshot, self);
    }
}

void special_workspace_init(struct special_workspace *self, struct event *event, struct surface *surface,
                            void (*changed)(void *, bool), void *data)
{
    static const struct wl_registry_listener registry_listener = {.global = global, .global_remove = global_remove};
    static const struct wl_surface_listener surface_listener = {.enter = enter, .leave = leave};
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    const char *instance = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    *self = (struct special_workspace){0};
    if (!runtime || !*runtime || !instance || !*instance) return;
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    int len = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/hypr/%s/.socket2.sock", runtime, instance);
    if (len < 0 || (size_t)len >= sizeof(addr.sun_path)) return;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return;
    }
    *self = (struct special_workspace){.event = event,
                                       .changed = changed,
                                       .data = data,
                                       .active = true,
                                       .socket = {.fd = fd, .callback = on_socket, .data = self}};
    self->monitors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    wl_list_init(&self->outputs);
    self->registry = wl_display_get_registry(surface->wayland->display);
    wl_registry_add_listener(self->registry, &registry_listener, self);
    wl_surface_add_listener(surface->wl_surface, &surface_listener, self);
    event_add(event, &self->socket, EPOLLIN);
    load_job_init(&self->snapshot, event, query, NULL, on_snapshot, self);
}

void special_workspace_destroy(struct special_workspace *self)
{
    if (!self->registry) return;
    if (self->socket.fd >= 0) disconnect_socket(self);
    g_free(load_job_destroy(&self->snapshot));
    struct output *output, *next;
    wl_list_for_each_safe (output, next, &self->outputs, link) remove_output(output);
    wl_registry_destroy(self->registry);
    g_hash_table_destroy(self->monitors);
    *self = (struct special_workspace){0};
}
