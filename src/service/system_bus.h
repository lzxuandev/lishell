#ifndef LISHELL_SYSTEM_BUS_H
#define LISHELL_SYSTEM_BUS_H

#include "core/timer.h"

enum system_change
{
    EVENT_BATTERY_CHANGED,
    EVENT_NETWORK_CHANGED,
    EVENT_BLUETOOTH_CHANGED
};
#include <systemd/sd-bus.h>

enum
{
    SYSTEM_PATH_SIZE = 256
};
#define DBUS_PROPERTIES "org.freedesktop.DBus.Properties"

typedef struct system_endpoint SystemEndpoint;

typedef struct
{
    struct event *event;
    struct event_subscriber subscriber;
    struct timer timer;
    void (*changed)(void *, enum system_change);
    void *data;
    sd_bus *bus;
    bool processing;
    SystemEndpoint *endpoints;
} SystemBus;
struct system_endpoint
{
    SystemBus *system;
    SystemEndpoint *next;
    const char *name;
    enum system_change event;
    char owner[64];
    sd_bus_slot *owners, *signals, *lookup;
    struct timer timer;
    bool scheduled, autostart;
    void (*reset)(SystemEndpoint *endpoint);
    void (*refresh)(SystemEndpoint *endpoint);
    sd_bus_message_handler_t signal;
};

void system_bus_init(SystemBus *system, struct event *event, void (*changed)(void *, enum system_change), void *data);
void session_bus_init(SystemBus *bus, struct event *event);
void system_bus_update(SystemBus *system);
void system_bus_destroy(SystemBus *system);
void system_bus_arm(SystemBus *system);
void system_endpoint_init(SystemEndpoint *endpoint);
void system_endpoint_destroy(SystemEndpoint *endpoint);
void system_refresh(SystemEndpoint *endpoint);
void system_changed(SystemEndpoint *endpoint);
bool system_call(SystemEndpoint *endpoint, sd_bus_slot **slot, const char *path, const char *interface,
                 const char *method, sd_bus_message_handler_t reply, void *data, int timeout, const char *types, ...);
bool system_send(SystemEndpoint *endpoint, sd_bus_slot **slot, sd_bus_message *message, sd_bus_message_handler_t reply,
                 void *data, int timeout);
int system_property(sd_bus_message *message, const char **key, const char **type);
bool system_path(char *out, const char *path);
void system_label(char *out, size_t capacity, const void *bytes, size_t size);

#endif
