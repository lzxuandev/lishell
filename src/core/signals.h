#ifndef SIGNALS_H
#define SIGNALS_H

#include <signal.h>
#include "event.h"

struct signals
{
    struct event *event;
    struct event_subscriber subscriber;
    sigset_t old_mask;
};

void signals_init(struct signals *signals, struct event *event);
void signals_update(struct signals *signals);
void signals_destroy(struct signals *signals);

#endif
