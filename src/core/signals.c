#include "signals.h"

#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>

static void on_signal(uint32_t, void *data)
{
    signals_update(data);
}

void signals_init(struct signals *signals, struct event *event)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGQUIT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, &signals->old_mask);
    signals->event = event;
    signals->subscriber = (struct event_subscriber){
        .fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC),
        .callback = on_signal,
        .data = signals,
    };
    event_add(event, &signals->subscriber, EPOLLIN);
}

void signals_update(struct signals *signals)
{
    struct signalfd_siginfo info;
    read(signals->subscriber.fd, &info, sizeof(info));
    event_stop(signals->event);
}

void signals_destroy(struct signals *signals)
{
    event_remove(signals->event, &signals->subscriber);
    close(signals->subscriber.fd);
    sigprocmask(SIG_SETMASK, &signals->old_mask, NULL);
    *signals = (struct signals){0};
}
