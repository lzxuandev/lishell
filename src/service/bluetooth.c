#include "bluetooth.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define BLUEZ "org.bluez"
#define ADAPTER BLUEZ ".Adapter1"
#define DEVICE BLUEZ ".Device1"
#define AGENT BLUEZ ".Agent1"
#define MANAGER BLUEZ ".AgentManager1"
#define OBJECT_MANAGER "org.freedesktop.DBus.ObjectManager"
#define AGENT_PATH "/org/lishell/PairingAgent"

typedef struct
{
    char path[SYSTEM_PATH_SIZE];
    bool powered, discovering;
} Adapter;

static void changed(BluetoothService *bluetooth)
{
    system_changed(&bluetooth->endpoint);
}

static void clear_prompt(BluetoothService *bluetooth, bool cancel)
{
    if (bluetooth->prompt && cancel)
        sd_bus_reply_method_errorf(bluetooth->prompt, BLUEZ ".Error.Canceled", "Pairing canceled");
    bluetooth->prompt = sd_bus_message_unref(bluetooth->prompt);
    explicit_bzero(bluetooth->code, sizeof(bluetooth->code));
    bluetooth->auth = BT_AUTH_NONE;
    bluetooth->auth_serial++;
    system_bus_arm(bluetooth->endpoint.system);
}

static void finish(BluetoothService *bluetooth, const char *error)
{
    bluetooth->action = sd_bus_slot_unref(bluetooth->action);
    timer_stop(&bluetooth->pairing_timer);
    clear_prompt(bluetooth, true);
    bluetooth->operation = BT_IDLE;
    bluetooth->selected[0] = '\0';
    bluetooth->error = error;
    changed(bluetooth);
}

static void reset(SystemEndpoint *endpoint)
{
    BluetoothService *bluetooth = (BluetoothService *)endpoint;
    bluetooth->query = sd_bus_slot_unref(bluetooth->query);
    bluetooth->radio = sd_bus_slot_unref(bluetooth->radio);
    bluetooth->discovery = sd_bus_slot_unref(bluetooth->discovery);
    bluetooth->action = sd_bus_slot_unref(bluetooth->action);
    bluetooth->registration = sd_bus_slot_unref(bluetooth->registration);
    timer_stop(&bluetooth->pairing_timer);
    clear_prompt(bluetooth, true);
    bluetooth->operation = BT_IDLE;
    bluetooth->adapter[0] = bluetooth->discovery_path[0] = bluetooth->selected[0] = '\0';
    bluetooth->powered = bluetooth->discovering = bluetooth->radio_pending = bluetooth->refresh_pending = false;
    bluetooth->discovery_owned = bluetooth->discovery_blocked = bluetooth->registered = bluetooth->registration_tried =
        false;
    bluetooth->error = NULL;
    g_array_set_size(bluetooth->devices, 0);
}

static const char *method_error(sd_bus_message *message, const char *fallback)
{
    const sd_bus_error *error = sd_bus_message_get_error(message);
    if (!error) return NULL;
    if (sd_bus_error_has_name(error, BLUEZ ".Error.NotAuthorized") ||
        sd_bus_error_has_name(error, SD_BUS_ERROR_ACCESS_DENIED))
        return "Authorization required";
    if (sd_bus_error_has_name(error, BLUEZ ".Error.AuthenticationRejected")) return "Pairing rejected";
    if (sd_bus_error_has_name(error, BLUEZ ".Error.AuthenticationCanceled")) return "Pairing canceled";
    if (sd_bus_error_has_name(error, BLUEZ ".Error.AuthenticationTimeout") ||
        sd_bus_error_has_name(error, SD_BUS_ERROR_NO_REPLY))
        return "Bluetooth request timed out";
    return fallback;
}

static void reconcile(BluetoothService *bluetooth);

static int discovery_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    bluetooth->discovery = sd_bus_slot_unref(bluetooth->discovery);
    bool starting = !bluetooth->discovery_owned;
    if (starting) {
        bluetooth->error = method_error(message, "Could not start discovery");
        bluetooth->discovery_owned = !bluetooth->error;
        bluetooth->discovery_blocked = !!bluetooth->error;
    } else {
        // BlueZ drops the caller's session when its adapter disappears or powers off.
        bluetooth->error = method_error(message, "Could not stop discovery");
        if (!bluetooth->error || !bluetooth->powered || strcmp(bluetooth->adapter, bluetooth->discovery_path))
            bluetooth->discovery_owned = false;
        else
            bluetooth->discovery_blocked = true;
    }
    if (!bluetooth->discovery_owned) bluetooth->discovery_path[0] = '\0';
    reconcile(bluetooth);
    system_refresh(&bluetooth->endpoint);
    changed(bluetooth);
    return 0;
}

static void reconcile(BluetoothService *bluetooth)
{
    if (bluetooth->discovery || bluetooth->discovery_blocked) return;
    bool want = bluetooth->wants_discovery && bluetooth->powered && !bluetooth->radio_pending;
    if (bluetooth->discovery_owned) {
        if (want && !strcmp(bluetooth->adapter, bluetooth->discovery_path)) return;
        system_call(&bluetooth->endpoint, &bluetooth->discovery, bluetooth->discovery_path, ADAPTER, "StopDiscovery",
                    discovery_reply, bluetooth, 10000, NULL);
    } else if (want) {
        strcpy(bluetooth->discovery_path, bluetooth->adapter);
        if (!system_call(&bluetooth->endpoint, &bluetooth->discovery, bluetooth->discovery_path, ADAPTER,
                         "StartDiscovery", discovery_reply, bluetooth, 10000, NULL))
            bluetooth->discovery_path[0] = '\0';
    }
}

void bluetooth_discovery(BluetoothService *bluetooth, bool enable, bool retry)
{
    if (retry || bluetooth->wants_discovery != enable) bluetooth->discovery_blocked = false;
    bluetooth->wants_discovery = enable;
    reconcile(bluetooth);
}

static int radio_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    bluetooth->radio = sd_bus_slot_unref(bluetooth->radio);
    bluetooth->error = method_error(message, "Unable to change Bluetooth radio");
    if (bluetooth->error) bluetooth->radio_pending = false;
    system_refresh(&bluetooth->endpoint);
    changed(bluetooth);
    return 0;
}

void bluetooth_toggle(BluetoothService *bluetooth)
{
    if (!*bluetooth->adapter || bluetooth->radio_pending) return;
    if (bluetooth->powered) bluetooth_cancel_pairing(bluetooth);
    bluetooth->radio_pending = true;
    bluetooth->discovery_blocked = false;
    reconcile(bluetooth);
    bluetooth->error = NULL;
    if (!system_call(&bluetooth->endpoint, &bluetooth->radio, bluetooth->adapter, DBUS_PROPERTIES, "Set", radio_reply,
                     bluetooth, 10000, "ssv", ADAPTER, "Powered", "b", !bluetooth->powered)) {
        bluetooth->radio_pending = false;
        bluetooth->error = "Unable to change Bluetooth radio";
    }
    changed(bluetooth);
}

static void cancel_pairing(BluetoothService *bluetooth, const char *error);

static int operation_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    bluetooth->action = sd_bus_slot_unref(bluetooth->action);
    const char *failure =
        method_error(message, bluetooth->operation == BT_PAIR ? "Pairing failed" : "Bluetooth operation failed");
    if (bluetooth->operation == BT_PAIR && sd_bus_message_is_method_error(message, SD_BUS_ERROR_NO_REPLY)) {
        cancel_pairing(bluetooth, failure);
        return 0;
    }
    if (!failure && bluetooth->operation == BT_PAIR) {
        timer_stop(&bluetooth->pairing_timer);
        clear_prompt(bluetooth, true);
        bluetooth->operation = BT_CONNECT;
        if (system_call(&bluetooth->endpoint, &bluetooth->action, bluetooth->selected, DEVICE, "Connect",
                        operation_reply, bluetooth, 20000, NULL)) {
            changed(bluetooth);
            return 0;
        }
        failure = "Paired, but unable to connect";
    }
    finish(bluetooth, failure);
    system_refresh(&bluetooth->endpoint);
    return 0;
}

static void cancel_pairing(BluetoothService *bluetooth, const char *error)
{
    if (bluetooth->operation != BT_PAIR) return;
    system_call(&bluetooth->endpoint, NULL, bluetooth->selected, DEVICE, "CancelPairing", NULL, NULL, 5000, NULL);
    finish(bluetooth, error);
}

void bluetooth_cancel_pairing(BluetoothService *bluetooth)
{
    cancel_pairing(bluetooth, NULL);
}

static void pairing_timeout(uint64_t, void *data)
{
    BluetoothService *bluetooth = data;
    cancel_pairing(bluetooth, "Pairing timed out");
}

static int agent_call(sd_bus_message *message, void *data, sd_bus_error *error)
{
    BluetoothService *bluetooth = data;
    const char *sender = sd_bus_message_get_sender(message), *method = sd_bus_message_get_member(message);
    if (!sender || strcmp(sender, bluetooth->endpoint.owner) || !method) goto reject;
    if (!strcmp(method, "Cancel") || !strcmp(method, "Release")) {
        clear_prompt(bluetooth, true);
        if (!strcmp(method, "Release")) {
            bluetooth->registered = false;
            cancel_pairing(bluetooth, "Pairing agent released");
        }
        changed(bluetooth);
        return sd_bus_reply_method_return(message, "");
    }
    const char *device;
    if (bluetooth->operation != BT_PAIR || sd_bus_message_read(message, "o", &device) <= 0 ||
        strcmp(device, bluetooth->selected) || bluetooth->prompt)
        goto reject;
    enum bluetooth_auth auth;
    if (!strcmp(method, "RequestPinCode"))
        auth = BT_AUTH_PIN;
    else if (!strcmp(method, "RequestPasskey"))
        auth = BT_AUTH_PASSKEY;
    else if (!strcmp(method, "RequestConfirmation") || !strcmp(method, "DisplayPasskey")) {
        uint32_t code;
        if (sd_bus_message_read(message, "u", &code) <= 0 || code > 999999) goto reject;
        snprintf(bluetooth->code, sizeof(bluetooth->code), "%06u", code);
        auth = !strcmp(method, "RequestConfirmation") ? BT_AUTH_CONFIRM : BT_AUTH_DISPLAY;
    } else if (!strcmp(method, "DisplayPinCode")) {
        const char *code;
        if (sd_bus_message_read(message, "s", &code) <= 0 || strlen(code) > 16) goto reject;
        system_label(bluetooth->code, sizeof(bluetooth->code), code, strlen(code));
        auth = BT_AUTH_DISPLAY;
    } else if (!strcmp(method, "RequestAuthorization") || !strcmp(method, "AuthorizeService"))
        auth = BT_AUTH_AUTHORIZE;
    else
        goto reject;
    bluetooth->auth = auth;
    bluetooth->auth_serial++;
    if (auth != BT_AUTH_DISPLAY) bluetooth->prompt = sd_bus_message_ref(message);
    changed(bluetooth);
    return auth == BT_AUTH_DISPLAY ? sd_bus_reply_method_return(message, "") : 1;
reject:
    return sd_bus_error_set_const(error, BLUEZ ".Error.Rejected", "No matching explicit pairing request");
}

static const sd_bus_vtable agent_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPinCode", "o", "s", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPinCode", "os", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPasskey", "o", "u", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AuthorizeService", "os", "", agent_call, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

void bluetooth_authorize(BluetoothService *bluetooth, const char *code)
{
    if (!bluetooth->prompt) return;
    size_t length = strlen(code);
    unsigned passkey = 0;
    const char *types = "";
    if (bluetooth->auth == BT_AUTH_PIN) {
        if (!length || length > 16 || !g_utf8_validate(code, length, NULL)) goto invalid;
        types = "s";
    } else if (bluetooth->auth == BT_AUTH_PASSKEY) {
        if (!length || length > 6) goto invalid;
        for (size_t i = 0; i < length; i++) {
            if (!g_ascii_isdigit(code[i])) goto invalid;
            passkey = passkey * 10 + code[i] - '0';
        }
        types = "u";
    }
    sd_bus_message *reply = NULL;
    int result = sd_bus_message_new_method_return(bluetooth->prompt, &reply);
    if (result >= 0) {
        sd_bus_message_sensitive(reply);
        if (*types == 's')
            result = sd_bus_message_append(reply, types, code);
        else if (*types == 'u')
            result = sd_bus_message_append(reply, types, passkey);
        if (result >= 0) result = sd_bus_send(bluetooth->endpoint.system->bus, reply, NULL);
    }
    sd_bus_message_unref(reply);
    if (result < 0)
        cancel_pairing(bluetooth, "Could not answer pairing request");
    else {
        clear_prompt(bluetooth, false);
        bluetooth->error = NULL;
        changed(bluetooth);
    }
    return;
invalid:
    bluetooth->error =
        bluetooth->auth == BT_AUTH_PASSKEY ? "Enter a numeric passkey (up to six digits)" : "Enter a PIN (1–16 bytes)";
    changed(bluetooth);
}

static int registration_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    bluetooth->registration = sd_bus_slot_unref(bluetooth->registration);
    bluetooth->registered = !sd_bus_message_is_method_error(message, NULL);
    return 0;
}

static void read_object(sd_bus_message *message, const char *path, Adapter *adapter, BluetoothDevice *device)
{
    if (sd_bus_message_enter_container(message, 'a', "{sa{sv}}") <= 0) return;
    while (sd_bus_message_enter_container(message, 'e', "sa{sv}") > 0) {
        const char *interface;
        if (sd_bus_message_read(message, "s", &interface) <= 0) return;
        bool is_adapter = !strcmp(interface, ADAPTER), is_device = !strcmp(interface, DEVICE);
        if (!is_adapter && !is_device) {
            if (sd_bus_message_skip(message, "a{sv}") < 0 || sd_bus_message_exit_container(message) < 0) return;
            continue;
        }
        if (sd_bus_message_enter_container(message, 'a', "{sv}") <= 0) return;
        const char *key, *type;
        char name[128] = "";
        int entry;
        while ((entry = system_property(message, &key, &type)) > 0) {
            int result;
            if (!strcmp(type, "b")) {
                int value;
                result = sd_bus_message_read(message, "v", "b", &value);
                if (result > 0) {
                    if (is_adapter && !strcmp(key, "Powered"))
                        adapter->powered = value != 0;
                    else if (is_adapter && !strcmp(key, "Discovering"))
                        adapter->discovering = value != 0;
                    else if (is_device && !strcmp(key, "Paired"))
                        device->paired = value != 0;
                    else if (is_device && !strcmp(key, "Connected"))
                        device->connected = value != 0;
                }
            } else if (is_device && !strcmp(type, "o") && !strcmp(key, "Adapter")) {
                const char *value;
                result = sd_bus_message_read(message, "v", "o", &value);
                if (result > 0) system_path(device->adapter, value);
            } else if (is_device && !strcmp(type, "s")) {
                const char *value;
                result = sd_bus_message_read(message, "v", "s", &value);
                if (result > 0) {
                    if (!strcmp(key, "Alias"))
                        system_label(device->label, sizeof(device->label), value, strnlen(value, 256));
                    else if (!strcmp(key, "Name"))
                        system_label(name, sizeof(name), value, strnlen(value, 256));
                    else if (!strcmp(key, "Icon"))
                        g_strlcpy(device->icon, value, sizeof(device->icon));
                }
            } else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) return;
        }
        if (entry < 0 || sd_bus_message_exit_container(message) < 0 || sd_bus_message_exit_container(message) < 0)
            return;
        if (is_adapter) system_path(adapter->path, path);
        if (is_device) {
            system_path(device->path, path);
            if (!*device->label) strcpy(device->label, *name ? name : "Bluetooth device");
        }
    }
    sd_bus_message_exit_container(message);
}

static int compare_device(const void *left, const void *right)
{
    const BluetoothDevice *a = left, *b = right;
    if (a->connected != b->connected) return b->connected - a->connected;
    if (a->paired != b->paired) return b->paired - a->paired;
    int cmp = g_ascii_strcasecmp(a->label, b->label);
    return cmp ? cmp : strcmp(a->path, b->path);
}

static int objects_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    bluetooth->query = sd_bus_slot_unref(bluetooth->query);
    GArray *devices = g_array_new(false, false, sizeof(BluetoothDevice));
    Adapter best = {0};
    if (sd_bus_message_enter_container(message, 'a', "{oa{sa{sv}}}") > 0) {
        while (sd_bus_message_enter_container(message, 'e', "oa{sa{sv}}") > 0) {
            const char *path;
            if (sd_bus_message_read(message, "o", &path) <= 0) break;
            Adapter adapter = {0};
            BluetoothDevice device;
            memset(&device, 0, sizeof(device));
            read_object(message, path, &adapter, &device);
            if (sd_bus_message_exit_container(message) < 0) break;
            if (*device.path && devices->len < 512) g_array_append_val(devices, device);
            if (!*adapter.path) continue;
            // Keep the current adapter, including when the user turns it off.
            if (!*best.path || !strcmp(adapter.path, bluetooth->adapter) ||
                (strcmp(best.path, bluetooth->adapter) &&
                 (adapter.powered > best.powered ||
                  (adapter.powered == best.powered && strcmp(adapter.path, best.path) < 0))))
                best = adapter;
        }
    }
    unsigned count = 0;
    bool selected_exists = false;
    for (unsigned i = 0; i < devices->len; i++) {
        BluetoothDevice *device = &g_array_index(devices, BluetoothDevice, i);
        if (!*best.path || (strcmp(device->adapter, best.path) && !device->connected)) continue;
        selected_exists |= !strcmp(device->path, bluetooth->selected);
        g_array_index(devices, BluetoothDevice, count++) = *device;
    }
    g_array_set_size(devices, count);
    g_array_sort(devices, compare_device);
    bool adapter_changed = strcmp(best.path, bluetooth->adapter) != 0;
    bool radio_finished =
        bluetooth->radio_pending && !bluetooth->radio && !bluetooth->refresh_pending && !bluetooth->endpoint.scheduled;
    bool updated = adapter_changed || radio_finished || best.powered != bluetooth->powered ||
                   best.discovering != bluetooth->discovering || count != bluetooth->devices->len ||
                   (count && memcmp(devices->data, bluetooth->devices->data, count * sizeof(BluetoothDevice)));
    g_array_unref(bluetooth->devices);
    bluetooth->devices = devices;
    strcpy(bluetooth->adapter, best.path);
    bluetooth->powered = best.powered;
    bluetooth->discovering = best.discovering;
    if (radio_finished) bluetooth->radio_pending = false;
    if (adapter_changed || !best.powered) bluetooth->discovery_blocked = false;
    if ((!selected_exists || !best.powered) && bluetooth->operation == BT_PAIR)
        cancel_pairing(bluetooth, "Device unavailable");
    reconcile(bluetooth);
    if (updated) changed(bluetooth);
    if (bluetooth->refresh_pending) system_refresh(&bluetooth->endpoint);
    bluetooth->refresh_pending = false;
    return 0;
}

static void refresh(SystemEndpoint *endpoint)
{
    BluetoothService *bluetooth = (BluetoothService *)endpoint;
    if (bluetooth->agent && !bluetooth->registration_tried) {
        bluetooth->registration_tried = true;
        system_call(endpoint, &bluetooth->registration, "/org/bluez", MANAGER, "RegisterAgent", registration_reply,
                    bluetooth, 5000, "os", AGENT_PATH, "KeyboardDisplay");
    }
    if (bluetooth->query)
        bluetooth->refresh_pending = true;
    else
        system_call(endpoint, &bluetooth->query, "/", OBJECT_MANAGER, "GetManagedObjects", objects_reply, bluetooth,
                    5000, NULL);
}

static int on_signal(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    BluetoothService *bluetooth = data;
    if (sd_bus_message_is_signal(message, OBJECT_MANAGER, "InterfacesAdded"))
        system_refresh(&bluetooth->endpoint);
    else if (sd_bus_message_is_signal(message, OBJECT_MANAGER, "InterfacesRemoved")) {
        const char *path, *interface;
        if (sd_bus_message_read(message, "o", &path) > 0 && sd_bus_message_enter_container(message, 'a', "s") > 0) {
            while (sd_bus_message_read(message, "s", &interface) > 0) {
                if (!strcmp(interface, ADAPTER) && !strcmp(path, bluetooth->adapter)) {
                    bluetooth->adapter[0] = '\0';
                    bluetooth->powered = bluetooth->discovering = false;
                    g_array_set_size(bluetooth->devices, 0);
                    cancel_pairing(bluetooth, "Bluetooth adapter removed");
                    changed(bluetooth);
                } else if (!strcmp(interface, DEVICE)) {
                    for (unsigned i = 0; i < bluetooth->devices->len; i++) {
                        const BluetoothDevice *device = &g_array_index(bluetooth->devices, BluetoothDevice, i);
                        if (!strcmp(path, device->path)) {
                            g_array_remove_index(bluetooth->devices, i);
                            if (!strcmp(path, bluetooth->selected))
                                cancel_pairing(bluetooth, "Bluetooth device removed");
                            changed(bluetooth);
                            break;
                        }
                    }
                }
            }
        }
        bluetooth->query = sd_bus_slot_unref(bluetooth->query);
        system_refresh(&bluetooth->endpoint);
    } else if (sd_bus_message_is_signal(message, DBUS_PROPERTIES, "PropertiesChanged")) {
        const char *interface;
        if (sd_bus_message_read(message, "s", &interface) <= 0 ||
            (strcmp(interface, ADAPTER) && strcmp(interface, DEVICE)) ||
            sd_bus_message_enter_container(message, 'a', "{sv}") <= 0)
            return 0;
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            if (!strcmp(key, "Powered") || !strcmp(key, "Discovering") || !strcmp(key, "Connected") ||
                !strcmp(key, "Paired") || !strcmp(key, "Alias") || !strcmp(key, "Name") || !strcmp(key, "Icon")) {
                system_refresh(&bluetooth->endpoint);
                return 0;
            }
            if (sd_bus_message_skip(message, "v") < 0 || sd_bus_message_exit_container(message) < 0) return 0;
        }
        if (sd_bus_message_exit_container(message) >= 0 && sd_bus_message_enter_container(message, 'a', "s") > 0 &&
            sd_bus_message_read(message, "s", &key) > 0)
            system_refresh(&bluetooth->endpoint);
    }
    return 0;
}

void bluetooth_select(BluetoothService *bluetooth, const char *path, bool forget)
{
    if (bluetooth->operation != BT_IDLE || bluetooth->radio_pending) return;
    const BluetoothDevice *device = NULL;
    for (unsigned i = 0; i < bluetooth->devices->len; i++) {
        const BluetoothDevice *candidate = &g_array_index(bluetooth->devices, BluetoothDevice, i);
        if (!strcmp(path, candidate->path)) {
            device = candidate;
            break;
        }
    }
    if (!device || (!device->connected && !bluetooth->powered && !forget) || (forget && !device->paired)) return;
    bluetooth->error = NULL;
    strcpy(bluetooth->selected, device->path);
    bool sent = false;
    if (forget) {
        bluetooth->operation = BT_FORGET;
        sent = system_call(&bluetooth->endpoint, &bluetooth->action, device->adapter, ADAPTER, "RemoveDevice",
                           operation_reply, bluetooth, 15000, "o", path);
    } else if (device->connected || device->paired) {
        bluetooth->operation = device->connected ? BT_DISCONNECT : BT_CONNECT;
        sent = system_call(&bluetooth->endpoint, &bluetooth->action, path, DEVICE,
                           device->connected ? "Disconnect" : "Connect", operation_reply, bluetooth, 20000, NULL);
    } else if (!bluetooth->registered) {
        finish(bluetooth, "Pairing agent unavailable");
        return;
    } else {
        bluetooth->operation = BT_PAIR;
        timer_start(&bluetooth->pairing_timer, 60000, 0);
        sent = system_call(&bluetooth->endpoint, &bluetooth->action, path, DEVICE, "Pair", operation_reply, bluetooth,
                           60000, NULL);
    }
    if (sent)
        changed(bluetooth);
    else
        finish(bluetooth, "Unable to start Bluetooth operation");
}

void bluetooth_init(BluetoothService *bluetooth, SystemBus *system)
{
    timer_init(&bluetooth->pairing_timer, system->event, pairing_timeout, bluetooth);
    bluetooth->devices = g_array_new(false, false, sizeof(BluetoothDevice));
    bluetooth->endpoint = (SystemEndpoint){.system = system,
                                           .name = BLUEZ,
                                           .event = EVENT_BLUETOOTH_CHANGED,
                                           .reset = reset,
                                           .refresh = refresh,
                                           .signal = on_signal};
    if (system->bus)
        sd_bus_add_object_vtable(system->bus, &bluetooth->agent, AGENT_PATH, AGENT, agent_vtable, bluetooth);
    system_endpoint_init(&bluetooth->endpoint);
}

void bluetooth_destroy(BluetoothService *bluetooth)
{
    bluetooth_cancel_pairing(bluetooth);
    if (*bluetooth->discovery_path && (bluetooth->discovery_owned || bluetooth->discovery)) {
        system_call(&bluetooth->endpoint, NULL, bluetooth->discovery_path, ADAPTER, "StopDiscovery", NULL, NULL, 5000,
                    NULL);
    }
    if (bluetooth->registration_tried) {
        system_call(&bluetooth->endpoint, NULL, "/org/bluez", MANAGER, "UnregisterAgent", NULL, NULL, 5000, "o",
                    AGENT_PATH);
    }
    system_endpoint_destroy(&bluetooth->endpoint);
    timer_destroy(&bluetooth->pairing_timer);
    sd_bus_slot_unref(bluetooth->agent);
    g_array_unref(bluetooth->devices);
}
