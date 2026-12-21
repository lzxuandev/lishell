#include "battery.h"
#include <math.h>
#include <string.h>

#define UPOWER "org.freedesktop.UPower"
#define UPOWER_PATH "/org/freedesktop/UPower"
#define UPOWER_DEVICE UPOWER ".Device"

static void reset(SystemEndpoint *endpoint)
{
    BatteryService *battery = (BatteryService *)endpoint;
    battery->query = sd_bus_slot_unref(battery->query);
    battery->path[0] = '\0';
    battery->present = battery->refresh_pending = false;
}

static int properties_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BatteryService *battery = data;
    battery->query = sd_bus_slot_unref(battery->query);
    int present = 0;
    uint32_t state = 0, device = 0;
    double percent = NAN;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            int result;
            if (!strcmp(key, "IsPresent") && !strcmp(type, "b"))
                result = sd_bus_message_read(message, "v", "b", &present);
            else if (!strcmp(key, "Type") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "v", "u", &device);
            else if (!strcmp(key, "State") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "v", "u", &state);
            else if (!strcmp(key, "Percentage") && !strcmp(type, "d"))
                result = sd_bus_message_read(message, "v", "d", &percent);
            else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) break;
        }
    }
    bool valid = present && device == 2 && isfinite(percent);
    percent = valid ? fmax(0, fmin(100, percent)) : 0;
    bool changed = valid != battery->present || (valid && (percent != battery->percentage || state != battery->state));
    battery->present = valid;
    battery->percentage = percent;
    battery->state = state;
    if (changed) system_changed(&battery->endpoint);
    if (battery->refresh_pending) system_refresh(&battery->endpoint);
    battery->refresh_pending = false;
    return 0;
}

static int path_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BatteryService *battery = data;
    battery->query = sd_bus_slot_unref(battery->query);
    const char *path;
    if (!sd_bus_message_is_method_error(message, NULL) && sd_bus_message_read(message, "o", &path) > 0 &&
        system_path(battery->path, path))
        system_refresh(&battery->endpoint);
    return 0;
}

static void refresh(SystemEndpoint *endpoint)
{
    BatteryService *battery = (BatteryService *)endpoint;
    if (battery->query) {
        battery->refresh_pending = true;
    } else if (*battery->path) {
        system_call(endpoint, &battery->query, battery->path, DBUS_PROPERTIES, "GetAll", properties_reply, battery,
                    5000, "s", UPOWER_DEVICE);
    } else {
        system_call(endpoint, &battery->query, UPOWER_PATH, UPOWER, "GetDisplayDevice", path_reply, battery, 5000,
                    NULL);
    }
}

static int on_signal(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BatteryService *battery = data;
    const char *path = sd_bus_message_get_path(message), *interface;
    if ((sd_bus_message_is_signal(message, DBUS_PROPERTIES, "PropertiesChanged") && path &&
         !strcmp(path, battery->path) && sd_bus_message_read(message, "s", &interface) > 0 &&
         !strcmp(interface, UPOWER_DEVICE)) ||
        sd_bus_message_is_signal(message, UPOWER, "DeviceAdded") ||
        sd_bus_message_is_signal(message, UPOWER, "DeviceRemoved")) {
        system_refresh(&battery->endpoint);
    }
    return 0;
}

void battery_init(BatteryService *battery, SystemBus *system)
{
    battery->endpoint = (SystemEndpoint){.system = system,
                                         .name = UPOWER,
                                         .event = EVENT_BATTERY_CHANGED,
                                         .autostart = true,
                                         .reset = reset,
                                         .refresh = refresh,
                                         .signal = on_signal};
    system_endpoint_init(&battery->endpoint);
}

void battery_destroy(BatteryService *battery)
{
    system_endpoint_destroy(&battery->endpoint);
}
