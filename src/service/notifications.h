#ifndef LISHELL_NOTIFICATIONS_H
#define LISHELL_NOTIFICATIONS_H

#include "system_bus.h"
#include <glib.h>

struct notification
{
    uint32_t id;
    char *text;
    char *icon;
    char *desktop_entry;
};

struct notifications
{
    SystemBus bus;
    sd_bus_slot *slot;
    GQueue pending;
    uint32_t next_id;
    void (*changed)(void *);
    void *data;
};

enum notification_close_reason
{
    NOTIFICATION_EXPIRED = 1,
    NOTIFICATION_DISMISSED = 2,
    NOTIFICATION_CLOSED = 3,
};

void notifications_init(struct notifications *self, struct event *event, void (*changed)(void *), void *data);
void notifications_destroy(struct notifications *self);
const struct notification *notifications_front(const struct notifications *self);
void notifications_close(struct notifications *self, uint32_t id, enum notification_close_reason reason);

#endif
