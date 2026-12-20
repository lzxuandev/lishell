#ifndef SPECIAL_WORKSPACE_H
#define SPECIAL_WORKSPACE_H

#include "core/load_job.h"
#include <wayland-client.h>

struct surface;

struct special_workspace
{
    struct event *event;
    struct event_subscriber socket;
    struct load_job snapshot;
    struct wl_registry *registry;
    struct wl_list outputs;
    GHashTable *monitors;
    char line[4096];
    size_t length;
    bool active;
    bool refresh_pending;
    void (*changed)(void *, bool);
    void *data;
};

void special_workspace_init(struct special_workspace *self, struct event *event, struct surface *surface,
                            void (*changed)(void *, bool), void *data);
void special_workspace_destroy(struct special_workspace *self);

#endif
