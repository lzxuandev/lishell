#include "system_bus.h"
#include <glib.h>
#include <sys/epoll.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define DBUS "org.freedesktop.DBus"
#define DBUS_PATH "/org/freedesktop/DBus"

static void set_owner(SystemEndpoint *endpoint, const char *owner);

static void on_fd(uint32_t, void *data)
{
    system_bus_update(data);
}
static void on_timeout(uint64_t, void *data)
{
    system_bus_update(data);
}

static void bus_init(SystemBus *system, struct event *event, bool session,
                     void (*changed)(void *, enum system_change), void *data)
{
    *system = (SystemBus){.event = event, .changed = changed, .data = data};
    timer_init(&system->timer, event, on_timeout, system);
    int result = session ? sd_bus_open_user(&system->bus) : sd_bus_open_system(&system->bus);
    if (result < 0) return;
    system->subscriber = (struct event_subscriber){.fd = sd_bus_get_fd(system->bus), .callback = on_fd, .data = system};
    event_add(event, &system->subscriber, EPOLLIN);
    system_bus_arm(system);
}

void system_bus_init(SystemBus *system, struct event *event, void (*changed)(void *, enum system_change), void *data)
{
    bus_init(system, event, false, changed, data);
}

void session_bus_init(SystemBus *bus, struct event *event)
{
    bus_init(bus, event, true, NULL, NULL);
}

static void disconnect_bus(SystemBus *system)
{
    if (!system->bus) return;
    event_remove(system->event, &system->subscriber);
    timer_stop(&system->timer);
    system->bus = sd_bus_close_unref(system->bus);
    for (SystemEndpoint *endpoint = system->endpoints; endpoint; endpoint = endpoint->next) set_owner(endpoint, "");
}

void system_bus_update(SystemBus *system)
{
    if (!system->bus) return;
    system->processing = true;
    int result = 0;
    for (int i = 0; i < 32; i++) {
        result = sd_bus_process(system->bus, NULL);
        if (result <= 0) break;
    }
    system->processing = false;
    if (result < 0)
        disconnect_bus(system);
    else if (result > 0)
        timer_start(&system->timer, 1, 0);
    else
        system_bus_arm(system);
}

void system_bus_destroy(SystemBus *system)
{
    disconnect_bus(system);
    timer_destroy(&system->timer);
}

void system_bus_arm(SystemBus *system)
{
    if (!system->bus || system->processing) return;
    int events = sd_bus_get_events(system->bus);
    uint64_t deadline;
    if (events < 0 || sd_bus_get_timeout(system->bus, &deadline) < 0) {
        disconnect_bus(system);
        return;
    }
    event_modify(system->event, &system->subscriber, events);
    if (deadline == UINT64_MAX)
        timer_stop(&system->timer);
    else {
        uint64_t now = g_get_monotonic_time();
        timer_start(&system->timer, deadline > now ? (deadline - now + 999) / 1000 : 1, 0);
    }
}

static void refresh_now(uint64_t, void *data)
{
    SystemEndpoint *endpoint = data;
    endpoint->scheduled = false;
    if (*endpoint->owner && endpoint->system->bus) endpoint->refresh(endpoint);
}

void system_refresh(SystemEndpoint *endpoint)
{
    if (!*endpoint->owner || endpoint->scheduled) return;
    endpoint->scheduled = true;
    timer_start(&endpoint->timer, 60, 0);
}

void system_changed(SystemEndpoint *endpoint)
{
    endpoint->system->changed(endpoint->system->data, endpoint->event);
}

static void set_owner(SystemEndpoint *endpoint, const char *owner)
{
    if (strlen(owner) >= sizeof(endpoint->owner) || !strcmp(owner, endpoint->owner)) return;
    endpoint->owner[0] = '\0';
    timer_stop(&endpoint->timer);
    endpoint->scheduled = false;
    endpoint->reset(endpoint);
    strcpy(endpoint->owner, owner);
    system_changed(endpoint);
    system_refresh(endpoint);
}

static int owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    SystemEndpoint *endpoint = data;
    const char *name, *old, *owner;
    if (sd_bus_message_read(message, "sss", &name, &old, &owner) > 0 && !strcmp(name, endpoint->name)) {
        endpoint->lookup = sd_bus_slot_unref(endpoint->lookup);
        set_owner(endpoint, owner);
    }
    return 0;
}

static int activation_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message;
    (void)error;
    SystemEndpoint *endpoint = data;
    endpoint->lookup = sd_bus_slot_unref(endpoint->lookup);
    return 0;
}

static int owner_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    SystemEndpoint *endpoint = data;
    endpoint->lookup = sd_bus_slot_unref(endpoint->lookup);
    const char *owner;
    if (endpoint->autostart && sd_bus_message_is_method_error(message, SD_BUS_ERROR_NAME_HAS_NO_OWNER)) {
        // GetNameOwner does not activate services. The owner watch handles successful activation.
        sd_bus_call_method_async(endpoint->system->bus, &endpoint->lookup, DBUS, DBUS_PATH, DBUS,
                                 "StartServiceByName", activation_reply, endpoint, "su", endpoint->name, 0u);
    } else if (!sd_bus_message_is_method_error(message, NULL) && sd_bus_message_read(message, "s", &owner) > 0) {
        set_owner(endpoint, owner);
    }
    return 0;
}

static int on_signal(sd_bus_message *message, void *data, sd_bus_error *error)
{
    SystemEndpoint *endpoint = data;
    const char *sender = sd_bus_message_get_sender(message);
    if (!sender || strcmp(sender, endpoint->owner)) return 0;
    return endpoint->signal(message, data, error);
}

void system_endpoint_init(SystemEndpoint *endpoint)
{
    timer_init(&endpoint->timer, endpoint->system->event, refresh_now, endpoint);
    sd_bus *bus = endpoint->system->bus;
    if (!bus) return;
    char match[256];
    snprintf(match, sizeof(match),
             "type='signal',sender='" DBUS "',interface='" DBUS "',member='NameOwnerChanged',arg0='%s'",
             endpoint->name);
    sd_bus_add_match_async(bus, &endpoint->owners, match, owner_changed, NULL, endpoint);
    snprintf(match, sizeof(match), "type='signal',sender='%s'", endpoint->name);
    sd_bus_add_match_async(bus, &endpoint->signals, match, on_signal, NULL, endpoint);
    sd_bus_call_method_async(bus, &endpoint->lookup, DBUS, DBUS_PATH, DBUS, "GetNameOwner", owner_reply, endpoint, "s",
                             endpoint->name);
    endpoint->next = endpoint->system->endpoints;
    endpoint->system->endpoints = endpoint;
    system_bus_arm(endpoint->system);
}

void system_endpoint_destroy(SystemEndpoint *endpoint)
{
    if (!endpoint->system) return;
    SystemEndpoint **link = &endpoint->system->endpoints;
    while (*link && *link != endpoint) link = &(*link)->next;
    if (*link) *link = endpoint->next;
    endpoint->next = NULL;
    timer_destroy(&endpoint->timer);
    endpoint->scheduled = false;
    if (endpoint->reset) endpoint->reset(endpoint);
    endpoint->owners = sd_bus_slot_unref(endpoint->owners);
    endpoint->signals = sd_bus_slot_unref(endpoint->signals);
    endpoint->lookup = sd_bus_slot_unref(endpoint->lookup);
    endpoint->owner[0] = '\0';
    endpoint->system = NULL;
}

bool system_send(SystemEndpoint *endpoint, sd_bus_slot **slot, sd_bus_message *message, sd_bus_message_handler_t reply,
                 void *data, int timeout)
{
    if (!endpoint->system->bus || !*endpoint->owner || (slot && *slot)) return false;
    sd_bus_message_set_allow_interactive_authorization(message, 1);
    int result;
    if (reply)
        result = sd_bus_call_async(endpoint->system->bus, slot, message, reply, data, (uint64_t)timeout * 1000);
    else {
        sd_bus_message_set_expect_reply(message, 0);
        result = sd_bus_send(endpoint->system->bus, message, NULL);
    }
    system_bus_arm(endpoint->system);
    return result >= 0;
}

bool system_call(SystemEndpoint *endpoint, sd_bus_slot **slot, const char *path, const char *interface,
                 const char *method, sd_bus_message_handler_t reply, void *data, int timeout, const char *types, ...)
{
    if (!endpoint->system->bus || !*endpoint->owner) return false;
    sd_bus_message *message = NULL;
    int result =
        sd_bus_message_new_method_call(endpoint->system->bus, &message, endpoint->owner, path, interface, method);
    if (result >= 0 && types) {
        va_list args;
        va_start(args, types);
        result = sd_bus_message_appendv(message, types, args);
        va_end(args);
    }
    bool sent = result >= 0 && system_send(endpoint, slot, message, reply, data, timeout);
    sd_bus_message_unref(message);
    return sent;
}

// Enter the next a{sv} entry and expose the variant's contained signature.
int system_property(sd_bus_message *message, const char **key, const char **type)
{
    int result = sd_bus_message_enter_container(message, 'e', "sv");
    if (result <= 0) return result;
    if (sd_bus_message_read(message, "s", key) <= 0 || sd_bus_message_peek_type(message, NULL, type) <= 0) return -1;
    return 1;
}

bool system_path(char *out, const char *path)
{
    if (!path || !strcmp(path, "/") || strlen(path) >= SYSTEM_PATH_SIZE) return false;
    strcpy(out, path);
    return true;
}

void system_label(char *out, size_t capacity, const void *bytes, size_t size)
{
    const char *next = bytes;
    while (size && capacity > 1) {
        gunichar c = g_utf8_get_char_validated(next, size);
        size_t consumed = 1;
        if (c != (gunichar)-1 && c != (gunichar)-2) consumed = g_utf8_next_char(next) - next;
        if (c == (gunichar)-1 || c == (gunichar)-2 || !g_unichar_isprint(c) || g_unichar_type(c) == G_UNICODE_FORMAT)
            c = 0xfffd;
        char encoded[6];
        int n = g_unichar_to_utf8(c, encoded);
        if ((size_t)n >= capacity) break;
        memcpy(out, encoded, n);
        out += n;
        capacity -= n;
        next += consumed;
        size -= consumed;
    }
    *out = '\0';
}
