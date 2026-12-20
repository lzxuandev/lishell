#include "timer.h"

#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

static void on_timer(uint32_t, void *data)
{
    timer_update(data);
}

void timer_init(struct timer *timer, struct event *event, timer_callback_t callback, void *data)
{
    *timer = (struct timer){
        .event = event,
        .subscriber =
            {
                .fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK),
                .callback = on_timer,
                .data = timer,
            },
        .callback = callback,
        .data = data,
    };
    event_add(event, &timer->subscriber, EPOLLIN);
}

void timer_update(struct timer *timer)
{
    // Another event in this batch may already have rearmed the timer.
    uint64_t expirations = 0;
    read(timer->subscriber.fd, &expirations, sizeof(expirations));
    if (expirations) timer->callback(expirations, timer->data);
}

void timer_destroy(struct timer *timer)
{
    event_remove(timer->event, &timer->subscriber);
    close(timer->subscriber.fd);
    *timer = (struct timer){.subscriber.fd = -1};
}

void timer_start(struct timer *timer, uint64_t delay_ms, uint64_t interval_ms)
{
    struct itimerspec spec = {
        .it_value.tv_sec = delay_ms / 1000,
        .it_value.tv_nsec = (delay_ms % 1000) * 1000000,
        .it_interval.tv_sec = interval_ms / 1000,
        .it_interval.tv_nsec = (interval_ms % 1000) * 1000000,
    };
    timerfd_settime(timer->subscriber.fd, 0, &spec, NULL);
}

void timer_stop(struct timer *timer)
{
    timer_start(timer, 0, 0);
}
