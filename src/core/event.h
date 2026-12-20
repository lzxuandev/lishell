#ifndef EVENT_H
#define EVENT_H

#include <stdbool.h>
#include <stdint.h>

typedef void (*event_callback_t)(uint32_t events, void *data);

struct event_subscriber
{
    int fd;
    event_callback_t callback;
    void *data;
};

struct event
{
    int fd;
    bool running;
};

void event_init(struct event *event);
void event_update(struct event *event);
void event_destroy(struct event *event);

void event_add(struct event *event, struct event_subscriber *subscriber, uint32_t events);
void event_modify(struct event *event, struct event_subscriber *subscriber, uint32_t events);
void event_remove(struct event *event, struct event_subscriber *subscriber);

void event_stop(struct event *event);

#endif
