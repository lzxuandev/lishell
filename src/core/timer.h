#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

#include "event.h"

typedef void (*timer_callback_t)(uint64_t expirations, void *data);

struct timer
{
    struct event *event;
    struct event_subscriber subscriber;

    timer_callback_t callback;
    void *data;
};

void timer_init(struct timer *timer, struct event *event, timer_callback_t callback, void *data);
void timer_update(struct timer *timer);
void timer_destroy(struct timer *timer);

void timer_start(struct timer *timer, uint64_t delay_ms, uint64_t interval_ms);
void timer_stop(struct timer *timer);

#endif
