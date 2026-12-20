#ifndef LOAD_JOB_H
#define LOAD_JOB_H

#include <glib.h>
#include "event.h"

/* One outstanding blocking load per owner. Only the completion runs on the UI thread. */
struct load_job
{
    struct event *event;
    struct event_subscriber subscriber;
    GThread *thread;
    GThreadFunc load;
    void *argument;
    void (*complete)(void *owner, void *result);
    void *owner;
};

void load_job_init(struct load_job *job, struct event *event, GThreadFunc load, void *argument,
                   void (*complete)(void *, void *), void *owner);
void load_job_update(struct load_job *job);
/* Join an outstanding load at shutdown. The caller owns any returned result. */
void *load_job_destroy(struct load_job *job);

#endif
