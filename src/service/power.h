#ifndef SERVICE_POWER_H
#define SERVICE_POWER_H

#include "core/load_job.h"
#include <gio/gio.h>

enum power_action
{
    POWER_SUSPEND,
    POWER_REBOOT,
    POWER_SHUTDOWN,
    POWER_LOCK,
    POWER_WINDOWS,
    POWER_ACTION_COUNT
};

struct power_service
{
    struct event *event;
    struct load_job job;
    GCancellable *cancel;
    enum power_action action;
    void (*finished)(void *, const char *);
    void *data;
};

void power_service_init(struct power_service *self, struct event *event, void (*finished)(void *, const char *),
                        void *data);
void power_service_update(struct power_service *self, enum power_action action);
void power_service_destroy(struct power_service *self);

bool power_service_busy(const struct power_service *self);
uint64_t power_service_uptime(void);

#endif
