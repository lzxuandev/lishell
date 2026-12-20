#include "devices.h"

static void on_change(void *data, enum system_change change)
{
    struct devices *self = data;
    for (GSList *item = self->listeners; item; item = item->next) {
        struct device_listener *listener = item->data;
        listener->changed(listener->data, change);
    }
}

void devices_init(struct devices *self, struct event *event)
{
    *self = (struct devices){0};
    system_bus_init(&self->bus, event, on_change, self);
    network_init(&self->network, &self->bus);
    bluetooth_init(&self->bluetooth, &self->bus);
    battery_init(&self->battery, &self->bus);
}

void devices_destroy(struct devices *self)
{
    g_slist_free(self->listeners);
    self->listeners = NULL;
    battery_destroy(&self->battery);
    bluetooth_destroy(&self->bluetooth);
    network_destroy(&self->network);
    system_bus_destroy(&self->bus);
}

void devices_listen(struct devices *self, struct device_listener *listener)
{
    self->listeners = g_slist_prepend(self->listeners, listener);
}

void devices_unlisten(struct devices *self, struct device_listener *listener)
{
    self->listeners = g_slist_remove(self->listeners, listener);
}
