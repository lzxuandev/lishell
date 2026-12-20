#include "load_job.h"

#include <errno.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

static void *run_load(void *data)
{
    struct load_job *job = data;
    void *result = job->load(job->argument);
    while (eventfd_write(job->subscriber.fd, 1) < 0 && errno == EINTR) {
    }
    return result;
}

static void on_complete(uint32_t, void *data)
{
    load_job_update(data);
}

void load_job_init(struct load_job *job, struct event *event, GThreadFunc load, void *argument,
                   void (*complete)(void *, void *), void *owner)
{
    *job = (struct load_job){
        .event = event,
        .subscriber = {.fd = eventfd(0, EFD_CLOEXEC), .callback = on_complete, .data = job},
        .load = load,
        .argument = argument,
        .complete = complete,
        .owner = owner,
    };
    event_add(event, &job->subscriber, EPOLLIN);
    job->thread = g_thread_new("lishell-load", run_load, job);
}

void load_job_update(struct load_job *job)
{
    void (*complete)(void *, void *) = job->complete;
    void *owner = job->owner;
    void *result = load_job_destroy(job);
    complete(owner, result);
}

void *load_job_destroy(struct load_job *job)
{
    if (!job->thread) return NULL;
    event_remove(job->event, &job->subscriber);
    void *result = g_thread_join(job->thread);
    close(job->subscriber.fd);
    *job = (struct load_job){0};
    return result;
}
