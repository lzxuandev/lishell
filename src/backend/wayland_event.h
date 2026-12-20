#ifndef WAYLAND_EVENT_H
#define WAYLAND_EVENT_H

#include "core/event.h"

struct wayland;

struct wayland_event
{
    struct wayland *wayland;
    struct event *event;

    struct event_subscriber subscriber;

    uint32_t events;
};

void wayland_event_init(struct wayland_event *wayland_event, struct wayland *wayland, struct event *event);
void wayland_event_update(struct wayland_event *wayland_event);
void wayland_event_destroy(struct wayland_event *wayland_event);

#endif
