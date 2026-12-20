#include "event.h"

#include <sys/epoll.h>
#include <unistd.h>

enum
{
    MAX_EVENTS = 32
};

void event_init(struct event *event)
{
    *event = (struct event){.fd = epoll_create1(EPOLL_CLOEXEC), .running = true};
}

void event_update(struct event *event)
{
    struct epoll_event events[MAX_EVENTS];
    int count = epoll_wait(event->fd, events, MAX_EVENTS, -1);
    for (int i = 0; i < count && event->running; i++) {
        struct event_subscriber *subscriber = events[i].data.ptr;
        subscriber->callback(events[i].events, subscriber->data);
    }
}

void event_destroy(struct event *event)
{
    close(event->fd);
    *event = (struct event){.fd = -1};
}

void event_add(struct event *event, struct event_subscriber *subscriber, uint32_t events)
{
    struct epoll_event ev = {.events = events, .data.ptr = subscriber};
    epoll_ctl(event->fd, EPOLL_CTL_ADD, subscriber->fd, &ev);
}

void event_modify(struct event *event, struct event_subscriber *subscriber, uint32_t events)
{
    struct epoll_event ev = {.events = events, .data.ptr = subscriber};
    epoll_ctl(event->fd, EPOLL_CTL_MOD, subscriber->fd, &ev);
}

void event_remove(struct event *event, struct event_subscriber *subscriber)
{
    epoll_ctl(event->fd, EPOLL_CTL_DEL, subscriber->fd, NULL);
}

void event_stop(struct event *event)
{
    event->running = false;
}
