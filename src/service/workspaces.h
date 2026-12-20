#ifndef SERVICE_WORKSPACES_H
#define SERVICE_WORKSPACES_H

#include <wayland-client.h>

struct workspaces
{
    struct ext_workspace_manager_v1 *manager;
    struct wl_list handles;
    struct wl_list groups;
    char *active;
    void (*on_changed)(void *data, const char *name);
    void *data;
};

void workspaces_init(struct workspaces *self, struct ext_workspace_manager_v1 *manager);
void workspaces_update(struct workspaces *self);
void workspaces_destroy(struct workspaces *self);

void workspaces_set_listener(struct workspaces *self, void (*changed)(void *, const char *), void *data);
void workspaces_set_active(struct workspaces *self, const char *name);
const char *workspaces_get_active(const struct workspaces *self);

#endif
