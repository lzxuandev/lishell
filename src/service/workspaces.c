#include "workspaces.h"
#include "ext-workspace-v1-client-protocol.h"

#include <stdlib.h>
#include <string.h>

struct workspace
{
    struct ext_workspace_handle_v1 *handle;
    struct wl_list link;
    char *name;
    uint32_t state;
    uint32_t capabilities;
};

struct workspace_group
{
    struct ext_workspace_group_handle_v1 *handle;
    struct wl_list link;
};

static void on_name(void *data, struct ext_workspace_handle_v1 *, const char *name)
{
    struct workspace *ws = data;
    char *copy = strdup(name);
    free(ws->name);
    ws->name = copy;
}

static void on_state(void *data, struct ext_workspace_handle_v1 *, uint32_t state)
{
    struct workspace *ws = data;
    ws->state = state;
}

static void on_capabilities(void *data, struct ext_workspace_handle_v1 *, uint32_t capabilities)
{
    struct workspace *ws = data;
    ws->capabilities = capabilities;
}

static void on_removed(void *data, struct ext_workspace_handle_v1 *handle)
{
    struct workspace *ws = data;
    ext_workspace_handle_v1_destroy(handle);
    wl_list_remove(&ws->link);
    free(ws->name);
    free(ws);
}

static void on_id(void *, struct ext_workspace_handle_v1 *, const char *)
{
}

static void on_coordinates(void *, struct ext_workspace_handle_v1 *, struct wl_array *)
{
}

static const struct ext_workspace_handle_v1_listener workspace_listener = {
    .id = on_id,
    .name = on_name,
    .coordinates = on_coordinates,
    .state = on_state,
    .capabilities = on_capabilities,
    .removed = on_removed,
};

static void on_workspace(void *data, struct ext_workspace_manager_v1 *, struct ext_workspace_handle_v1 *handle)
{
    struct workspaces *self = data;
    struct workspace *ws = calloc(1, sizeof(*ws));
    ws->handle = handle;
    wl_list_insert(self->handles.prev, &ws->link);
    ext_workspace_handle_v1_add_listener(handle, &workspace_listener, ws);
}

static void on_group_removed(void *data, struct ext_workspace_group_handle_v1 *handle)
{
    struct workspace_group *group = data;
    ext_workspace_group_handle_v1_destroy(handle);
    wl_list_remove(&group->link);
    free(group);
}

static void on_group_capabilities(void *, struct ext_workspace_group_handle_v1 *, uint32_t)
{
}

static void on_output(void *, struct ext_workspace_group_handle_v1 *, struct wl_output *)
{
}

static void on_membership(void *, struct ext_workspace_group_handle_v1 *, struct ext_workspace_handle_v1 *)
{
}

static const struct ext_workspace_group_handle_v1_listener group_listener = {
    .capabilities = on_group_capabilities,
    .output_enter = on_output,
    .output_leave = on_output,
    .workspace_enter = on_membership,
    .workspace_leave = on_membership,
    .removed = on_group_removed,
};

static void on_group(void *data, struct ext_workspace_manager_v1 *, struct ext_workspace_group_handle_v1 *handle)
{
    struct workspaces *self = data;
    struct workspace_group *group = calloc(1, sizeof(*group));
    group->handle = handle;
    wl_list_insert(self->groups.prev, &group->link);
    ext_workspace_group_handle_v1_add_listener(handle, &group_listener, group);
}

static void on_done(void *data, struct ext_workspace_manager_v1 *)
{
    workspaces_update(data);
}

static void on_finished(void *data, struct ext_workspace_manager_v1 *)
{
    struct workspaces *self = data;
    self->manager = NULL;
    free(self->active);
    self->active = NULL;
    self->on_changed(self->data, NULL);
}

static const struct ext_workspace_manager_v1_listener manager_listener = {
    .workspace_group = on_group,
    .workspace = on_workspace,
    .done = on_done,
    .finished = on_finished,
};

void workspaces_init(struct workspaces *self, struct ext_workspace_manager_v1 *manager)
{
    *self = (struct workspaces){0};
    wl_list_init(&self->handles);
    wl_list_init(&self->groups);
    self->manager = manager;
    if (manager) ext_workspace_manager_v1_add_listener(manager, &manager_listener, self);
}

void workspaces_update(struct workspaces *self)
{
    struct workspace *ws;
    const char *name = NULL;
    wl_list_for_each (ws, &self->handles, link) {
        if (!ws->name || (ws->state & EXT_WORKSPACE_HANDLE_V1_STATE_HIDDEN)) continue;
        if (ws->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) {
            name = ws->name;
            break;
        }
    }

    if (!name && !self->active) return;
    if (name && self->active && strcmp(name, self->active) == 0) return;

    char *copy = name ? strdup(name) : NULL;
    free(self->active);
    self->active = copy;
    self->on_changed(self->data, copy);
}

void workspaces_destroy(struct workspaces *self)
{
    struct workspace *ws, *next;
    wl_list_for_each_safe (ws, next, &self->handles, link) {
        on_removed(ws, ws->handle);
    }
    struct workspace_group *group, *next_group;
    wl_list_for_each_safe (group, next_group, &self->groups, link) {
        on_group_removed(group, group->handle);
    }
    free(self->active);
    *self = (struct workspaces){0};
}

void workspaces_set_listener(struct workspaces *self, void (*changed)(void *, const char *), void *data)
{
    self->on_changed = changed;
    self->data = data;
}

const char *workspaces_get_active(const struct workspaces *self)
{
    return self->active;
}

void workspaces_set_active(struct workspaces *self, const char *name)
{
    if (!self->manager) return;
    struct workspace *ws;
    wl_list_for_each (ws, &self->handles, link) {
        if (!ws->name || strcmp(ws->name, name) != 0) continue;
        if (ws->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) return;
        if (!(ws->capabilities & EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE)) return;
        ext_workspace_handle_v1_activate(ws->handle);
        ext_workspace_manager_v1_commit(self->manager);
        return;
    }
}
