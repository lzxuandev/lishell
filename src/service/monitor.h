#ifndef SERVICE_MONITOR_H
#define SERVICE_MONITOR_H

#include "core/timer.h"

#include <stdbool.h>

enum
{
    MONITOR_SAMPLES = 60
};

struct monitor
{
    struct event *event;
    struct timer cpu_timer, drive_timer;

    // CPU history ring buffer: oldest first, samples[head] is the next write slot.
    double samples[MONITOR_SAMPLES];
    unsigned head, count;
    double cpu_usage;
    double cpu_temp;
    bool cpu_temp_valid;
    char temp_path[128];

    double drive_usage, drive_used, drive_total;
    char drive_type[16];

    bool active;
    unsigned long long prev_total, prev_idle;
    bool have_baseline;

    void (*changed)(void *);
    void *data;
};

void monitor_init(struct monitor *self, struct event *event, void (*changed)(void *), void *data);
void monitor_destroy(struct monitor *self);
void monitor_set_active(struct monitor *self, bool active);

#endif
