#ifndef SERVICE_DEVICES_H
#define SERVICE_DEVICES_H

#include "battery.h"
#include "bluetooth.h"
#include "network.h"

struct device_listener
{
    void (*changed)(void *, enum system_change);
    void *data;
};

struct devices
{
    SystemBus bus;
    NetworkService network;
    BluetoothService bluetooth;
    BatteryService battery;
    GSList *listeners;
};

void devices_init(struct devices *self, struct event *event);
void devices_destroy(struct devices *self);
void devices_listen(struct devices *self, struct device_listener *listener);
void devices_unlisten(struct devices *self, struct device_listener *listener);

#endif
