#include "wayland_event.h"
#include "wayland.h"

#include <errno.h>
#include <sys/epoll.h>
#include <wayland-client.h>

static void on_wayland_event(uint32_t events, void *data)
{
    struct wayland_event *self = data;
    if (events & (EPOLLERR | EPOLLHUP))
        event_stop(self->event);
    else if (events & EPOLLIN)
        wayland_update(self->wayland);
}

void wayland_event_init(struct wayland_event *self, struct wayland *wayland, struct event *event)
{
    *self = (struct wayland_event){
        .wayland = wayland,
        .event = event,
        .events = EPOLLIN,
        .subscriber =
            {
                .fd = wl_display_get_fd(wayland->display),
                .callback = on_wayland_event,
                .data = self,
            },
    };
    event_add(event, &self->subscriber, self->events);
}

void wayland_event_update(struct wayland_event *self)
{
    struct wl_display *display = self->wayland->display;
    wl_display_dispatch_pending(display);
    uint32_t events = EPOLLIN;
    if (wl_display_flush(display) < 0 && errno == EAGAIN) events |= EPOLLOUT;
    if (events != self->events) {
        self->events = events;
        event_modify(self->event, &self->subscriber, events);
    }
}

void wayland_event_destroy(struct wayland_event *self)
{
    event_remove(self->event, &self->subscriber);
    *self = (struct wayland_event){0};
}
