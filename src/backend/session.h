#ifndef BACKEND_SESSION_H
#define BACKEND_SESSION_H

#include "surface.h"
#include "core/event.h"

struct session
{
    struct wayland *wayland;
    struct event *event;
    struct wl_registry *registry;
    struct ext_session_lock_manager_v1 *manager;
    struct ext_session_lock_v1 *lock;
    struct wl_list outputs;
    bool locked, finished;
    bool (*draw)(void *, cairo_t *, const char *, int, int);
    void *data;
};

bool session_init(struct session *self, struct wayland *wayland, struct event *event,
                  bool (*draw)(void *, cairo_t *, const char *, int, int), void *data);
void session_update(struct session *self);
void session_destroy(struct session *self);
bool session_unlock(struct session *self);

#endif
