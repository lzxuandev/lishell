#include "network.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    connection_timeout = 30000,
    scan_interval = 15000
};

#define NM "org.freedesktop.NetworkManager"
#define NM_PATH "/org/freedesktop/NetworkManager"
#define NM_DEVICE NM ".Device"
#define NM_WIFI NM_DEVICE ".Wireless"
#define NM_AP NM ".AccessPoint"
#define NM_ACTIVE NM ".Connection.Active"
#define NM_SETTINGS NM ".Settings"
#define NM_PROFILE NM_SETTINGS ".Connection"
#define NM_SETTINGS_PATH NM_PATH "/Settings"

enum
{
    WIFI_DEVICE = 2,
    AP_PRIVATE = 1,
    AP_PSK = 0x100,
    AP_SAE = 0x400,
    AP_AUTH_MASK = 0xfff00,
    DEVICE_DISCONNECTED = 30,
    DEVICE_PREPARE = 40,
    DEVICE_ACTIVATED = 100,
    DEVICE_FAILED = 120,
    WIFI_LIMIT = 256,
    DEVICE_NO_SECRETS = 7,
    ACTIVE_NO_SECRETS = 9
};
typedef char ObjectPath[SYSTEM_PATH_SIZE];

static void changed(NetworkService *network)
{
    system_changed(&network->endpoint);
}

static const char *method_error(sd_bus_message *message, const char *fallback)
{
    const sd_bus_error *error = sd_bus_message_get_error(message);
    if (!error) return NULL;
    const char *name = error->name;
    if (name && (strstr(name, "PermissionDenied") || strstr(name, "AccessDenied") || strstr(name, "NotAuthorized")))
        return "Authorization required";
    if (name && strstr(name, "NoSecrets")) return "Additional authentication required";
    if (name && (strstr(name, "Timeout") || strstr(name, "NoReply"))) return "Request timed out";
    return fallback;
}

static void finish(NetworkService *network, const char *error)
{
    network->action = sd_bus_slot_unref(network->action);
    timer_stop(&network->operation_timer);
    if (network->operation == WIFI_CONNECT) {
        if (error && network->credentials_attempt)
            network->retry = network->selected;
        else if (!error)
            network->retry.length = 0;
    }
    network->credentials_attempt = false;
    network->operation = WIFI_IDLE;
    network->target_active[0] = '\0';
    network->error = error;
    changed(network);
}

static void reset(SystemEndpoint *endpoint)
{
    NetworkService *network = (NetworkService *)endpoint;
    network->query = sd_bus_slot_unref(network->query);
    network->radio = sd_bus_slot_unref(network->radio);
    network->scan = sd_bus_slot_unref(network->scan);
    network->action = sd_bus_slot_unref(network->action);
    timer_stop(&network->operation_timer);
    timer_stop(&network->scan_timer);
    network->last_request = 0;
    network->state = (WifiState){0};
    network->operation = WIFI_IDLE;
    network->target_active[0] = '\0';
    network->refresh_pending = network->scanning = network->radio_pending = network->credentials_attempt = false;
    network->retry.length = 0;
    network->error = NULL;
    g_array_set_size(network->rows, 0);
}

static unsigned security(const WifiAccessPoint *ap)
{
    unsigned modes = (ap->wpa & AP_AUTH_MASK) | ((ap->rsn & AP_AUTH_MASK) << 12);
    return modes | (ap->flags & AP_PRIVATE);
}

enum wifi_auth network_auth(const WifiAccessPoint *ap)
{
    if (ap->rsn & AP_SAE) return WIFI_SAE;
    if (ap->rsn & AP_PSK) return WIFI_PSK;
    return security(ap) || ap->wpa || ap->rsn ? WIFI_UNSUPPORTED : WIFI_OPEN;
}

static bool same_network(const WifiAccessPoint *a, const WifiAccessPoint *b)
{
    return a->length == b->length && !memcmp(a->ssid, b->ssid, a->length) && security(a) == security(b);
}

static int compare_ap(const void *left, const void *right)
{
    const WifiAccessPoint *a = left, *b = right;
    if (a->connected != b->connected) return b->connected - a->connected;
    if (a->strength != b->strength) return b->strength - a->strength;
    int cmp = g_ascii_strcasecmp(a->label, b->label);
    return cmp ? cmp : strcmp(a->path, b->path);
}

static bool scan_end(NetworkService *network)
{
    if (!network->scanning) return false;
    network->scanning = false;
    timer_stop(&network->scan_timer);
    return true;
}

static void commit(NetworkService *network)
{
    WifiState *next = &network->next;
    bool new_device = strcmp(next->device, network->state.device) != 0;
    bool needs_redraw = next->ready != network->state.ready || next->enabled != network->state.enabled ||
                        next->hardware != network->state.hardware || next->state != network->state.state || new_device;
    if (new_device || next->last_scan != network->state.last_scan || !next->enabled) needs_redraw |= scan_end(network);
    if (new_device) network->last_request = 0;
    if (network->radio_pending && !network->radio && !network->refresh_pending && !network->endpoint.scheduled) {
        network->radio_pending = false;
        needs_redraw = true;
    }
    network->state = *next;
    bool selected_present = false;
    for (unsigned i = 0; i < network->staged->len; i++) {
        WifiAccessPoint *ap = &g_array_index(network->staged, WifiAccessPoint, i);
        if (!strcmp(ap->path, network->selected.path) && same_network(ap, &network->selected)) selected_present = true;
    }
    g_array_sort(network->staged, compare_ap);
    unsigned count = 0;
    for (unsigned i = 0; i < network->staged->len; i++) {
        WifiAccessPoint *ap = &g_array_index(network->staged, WifiAccessPoint, i);
        bool duplicate = false;
        for (unsigned j = 0; j < count && !duplicate; j++)
            duplicate = same_network(ap, &g_array_index(network->staged, WifiAccessPoint, j));
        if (!duplicate && ap->length) g_array_index(network->staged, WifiAccessPoint, count++) = *ap;
    }
    g_array_set_size(network->staged, count);
    needs_redraw |= count != network->rows->len ||
                    (count && memcmp(network->rows->data, network->staged->data, count * sizeof(WifiAccessPoint)));
    GArray *old = network->rows;
    network->rows = network->staged;
    network->staged = old;
    if (network->operation != WIFI_IDLE &&
        (!next->enabled || !next->hardware || strcmp(network->target_device, next->device))) {
        finish(network, "Wireless device unavailable");
    } else if (!selected_present && (network->operation == WIFI_LOOKUP || network->operation == WIFI_PASSWORD)) {
        finish(network, "Access point no longer available");
    } else if (network->operation == WIFI_CONNECT && !network->action && *network->target_active) {
        if (next->state == DEVICE_ACTIVATED && !strcmp(network->target_active, next->active))
            finish(network, NULL);
        else if (next->state == DEVICE_FAILED)
            finish(network, "Connection failed; check credentials");
    } else if (network->operation == WIFI_DISCONNECT && !network->action &&
               strcmp(network->target_active, next->active)) {
        finish(network, NULL);
    }
    if (needs_redraw) changed(network);
    if (network->refresh_pending) system_refresh(&network->endpoint);
    network->refresh_pending = false;
}

static bool read_paths(sd_bus_message *message, GArray *paths)
{
    g_array_set_size(paths, 0);
    if (sd_bus_message_is_method_error(message, NULL) || sd_bus_message_enter_container(message, 'a', "o") <= 0)
        return false;
    const char *path;
    while (paths->len < WIFI_LIMIT && sd_bus_message_read(message, "o", &path) > 0) {
        ObjectPath copy = {0};
        if (system_path(copy, path)) g_array_append_val(paths, copy);
    }
    return true;
}

static void next_ap(NetworkService *network);

static int ap_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    WifiAccessPoint ap;
    memset(&ap, 0, sizeof(ap));
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            int result;
            if (!strcmp(key, "Ssid") && !strcmp(type, "ay")) {
                const void *bytes;
                size_t size;
                result = sd_bus_message_enter_container(message, 'v', "ay");
                if (result > 0) result = sd_bus_message_read_array(message, 'y', &bytes, &size);
                if (result > 0) {
                    if (size && size <= sizeof(ap.ssid)) {
                        ap.length = size;
                        memcpy(ap.ssid, bytes, size);
                        system_label(ap.label, sizeof(ap.label), bytes, size);
                    }
                    result = sd_bus_message_exit_container(message);
                }
            } else if (!strcmp(type, "s") && !strcmp(key, "HwAddress")) {
                const char *address;
                result = sd_bus_message_read(message, "v", "s", &address);
                if (result > 0) g_strlcpy(ap.bssid, address, sizeof(ap.bssid));
            } else if (!strcmp(type, "u") && !strcmp(key, "Flags"))
                result = sd_bus_message_read(message, "v", "u", &ap.flags);
            else if (!strcmp(type, "u") && !strcmp(key, "WpaFlags"))
                result = sd_bus_message_read(message, "v", "u", &ap.wpa);
            else if (!strcmp(type, "u") && !strcmp(key, "RsnFlags"))
                result = sd_bus_message_read(message, "v", "u", &ap.rsn);
            else if (!strcmp(type, "y") && !strcmp(key, "Strength"))
                result = sd_bus_message_read(message, "v", "y", &ap.strength);
            else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) break;
        }
        if (ap.length) {
            strcpy(ap.path, g_array_index(network->paths, ObjectPath, network->index - 1));
            ap.connected = network->next.state == DEVICE_ACTIVATED && !strcmp(ap.path, network->next.access_point);
            g_array_append_val(network->staged, ap);
        }
    }
    next_ap(network);
    return 0;
}

static void next_ap(NetworkService *network)
{
    while (network->index < network->paths->len) {
        const char *path = g_array_index(network->paths, ObjectPath, network->index++);
        if (system_call(&network->endpoint, &network->query, path, DBUS_PROPERTIES, "GetAll", ap_reply, network, 3000,
                        "s", NM_AP))
            return;
    }
    commit(network);
}

static int aps_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    read_paths(message, network->paths);
    network->index = 0;
    if (*network->next.access_point && network->paths->len < WIFI_LIMIT + 1) {
        bool seen = false;
        for (unsigned i = 0; i < network->paths->len; i++)
            seen |= !strcmp(g_array_index(network->paths, ObjectPath, i), network->next.access_point);
        if (!seen) g_array_append_vals(network->paths, network->next.access_point, 1);
    }
    next_ap(network);
    return 0;
}

static int wireless_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            const char *path;
            int result;
            if (!strcmp(key, "ActiveAccessPoint") && !strcmp(type, "o")) {
                result = sd_bus_message_read(message, "v", "o", &path);
                if (result > 0) system_path(network->next.access_point, path);
            } else if (!strcmp(key, "LastScan") && !strcmp(type, "x"))
                result = sd_bus_message_read(message, "v", "x", &network->next.last_scan);
            else if (!strcmp(key, "PermHwAddress") && !strcmp(type, "s")) {
                const char *address;
                result = sd_bus_message_read(message, "v", "s", &address);
                if (result > 0) g_strlcpy(network->next.permanent_mac, address, sizeof(network->next.permanent_mac));
            } else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) break;
        }
        if (network->next.enabled && network->next.hardware &&
            system_call(&network->endpoint, &network->query, network->next.device, NM_WIFI, "GetAllAccessPoints",
                        aps_reply, network, 5000, NULL))
            return 0;
    }
    commit(network);
    return 0;
}

static void next_device(NetworkService *network);

static int device_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    uint32_t type_id = 0, state = 0;
    int managed = 0;
    char active[SYSTEM_PATH_SIZE] = {0}, interface[64] = {0};
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            const char *path;
            int result;
            if (!strcmp(key, "DeviceType") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "v", "u", &type_id);
            else if (!strcmp(key, "State") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "v", "u", &state);
            else if (!strcmp(key, "Managed") && !strcmp(type, "b"))
                result = sd_bus_message_read(message, "v", "b", &managed);
            else if (!strcmp(key, "Interface") && !strcmp(type, "s")) {
                const char *value;
                result = sd_bus_message_read(message, "v", "s", &value);
                if (result > 0) g_strlcpy(interface, value, sizeof(interface));
            } else if (!strcmp(key, "ActiveConnection") && !strcmp(type, "o")) {
                result = sd_bus_message_read(message, "v", "o", &path);
                if (result > 0) system_path(active, path);
            } else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) break;
        }
    }
    if (type_id == WIFI_DEVICE && managed) {
        const char *path = g_array_index(network->paths, ObjectPath, network->index - 1);
        unsigned rank = (*active || (state >= DEVICE_PREPARE && state <= DEVICE_ACTIVATED)) ? 6
                        : state >= DEVICE_DISCONNECTED                                      ? 3
                                                                                            : 1;
        if (!strcmp(path, network->state.device)) rank++;
        if (rank > network->device_rank || (rank == network->device_rank && strcmp(path, network->next.device) < 0)) {
            network->device_rank = rank;
            strcpy(network->next.device, path);
            strcpy(network->next.active, active);
            strcpy(network->next.interface, interface);
            network->next.state = state;
        }
    }
    next_device(network);
    return 0;
}

static void next_device(NetworkService *network)
{
    while (network->index < network->paths->len) {
        const char *path = g_array_index(network->paths, ObjectPath, network->index++);
        if (system_call(&network->endpoint, &network->query, path, DBUS_PROPERTIES, "GetAll", device_reply, network,
                        3000, "s", NM_DEVICE))
            return;
    }
    if (*network->next.device && system_call(&network->endpoint, &network->query, network->next.device, DBUS_PROPERTIES,
                                             "GetAll", wireless_reply, network, 5000, "s", NM_WIFI))
        return;
    commit(network);
}

static int devices_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    read_paths(message, network->paths);
    network->index = 0;
    next_device(network);
    return 0;
}

static int root_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->query = sd_bus_slot_unref(network->query);
    int enabled = 0, hardware = 0;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        network->next.ready = true;
        const char *key, *type;
        while (system_property(message, &key, &type) > 0) {
            int result;
            if (!strcmp(key, "WirelessEnabled") && !strcmp(type, "b"))
                result = sd_bus_message_read(message, "v", "b", &enabled);
            else if (!strcmp(key, "WirelessHardwareEnabled") && !strcmp(type, "b"))
                result = sd_bus_message_read(message, "v", "b", &hardware);
            else
                result = sd_bus_message_skip(message, "v");
            if (result < 0 || sd_bus_message_exit_container(message) < 0) break;
        }
        network->next.enabled = enabled;
        network->next.hardware = hardware;
        if (system_call(&network->endpoint, &network->query, NM_PATH, NM, "GetDevices", devices_reply, network, 5000,
                        NULL))
            return 0;
    }
    commit(network);
    return 0;
}

static void refresh(SystemEndpoint *endpoint)
{
    NetworkService *network = (NetworkService *)endpoint;
    if (network->query) {
        network->refresh_pending = true;
        return;
    }
    network->next = (WifiState){.last_scan = -1};
    network->device_rank = 0;
    g_array_set_size(network->staged, 0);
    if (!system_call(endpoint, &network->query, NM_PATH, DBUS_PROPERTIES, "GetAll", root_reply, network, 5000, "s", NM))
        commit(network);
}

static bool relevant_properties(sd_bus_message *message)
{
    const char *interface;
    if (sd_bus_message_read(message, "s", &interface) <= 0) return false;
    if (!strcmp(interface, NM_AP) || !strcmp(interface, NM_WIFI)) return true;
    if (strcmp(interface, NM) && strcmp(interface, NM_DEVICE) && strcmp(interface, NM_ACTIVE)) return false;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") <= 0) return false;
    const char *key, *type;
    while (system_property(message, &key, &type) > 0) {
        if (!strcmp(key, "WirelessEnabled") || !strcmp(key, "WirelessHardwareEnabled") || !strcmp(key, "Managed") ||
            !strcmp(key, "ActiveConnection") || !strcmp(key, "State"))
            return true;
        if (sd_bus_message_skip(message, "v") < 0 || sd_bus_message_exit_container(message) < 0) return false;
    }
    if (sd_bus_message_exit_container(message) < 0 || sd_bus_message_enter_container(message, 'a', "s") <= 0)
        return false;
    return sd_bus_message_read(message, "s", &key) > 0;
}

static int on_signal(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    const char *path = sd_bus_message_get_path(message);
    if (sd_bus_message_is_signal(message, NM_ACTIVE, "StateChanged") && path && !strcmp(path, network->target_active)) {
        uint32_t state, reason;
        if (sd_bus_message_read(message, "uu", &state, &reason) > 0 && state == 4 &&
            network->operation == WIFI_CONNECT) {
            finish(network, reason == ACTIVE_NO_SECRETS ? "Additional authentication required"
                                                        : "Connection failed; check credentials");
        }
    }
    if (sd_bus_message_is_signal(message, NM_DEVICE, "StateChanged") && path && !strcmp(path, network->target_device) &&
        network->operation == WIFI_CONNECT && !network->action) {
        uint32_t state, previous, reason;
        if (sd_bus_message_read(message, "uuu", &state, &previous, &reason) > 0 && state == DEVICE_FAILED) {
            finish(network, reason == DEVICE_NO_SECRETS ? "Additional authentication required"
                                                        : "Connection failed; check credentials");
        }
    }
    if (sd_bus_message_is_signal(message, NM_WIFI, "AccessPointRemoved") && path &&
        !strcmp(path, network->state.device)) {
        const char *removed;
        if (sd_bus_message_read(message, "o", &removed) > 0) {
            if (network->query) {
                network->query = sd_bus_slot_unref(network->query);
                network->refresh_pending = false;
            }
            for (unsigned i = 0; i < network->rows->len; i++) {
                const WifiAccessPoint *ap = &g_array_index(network->rows, WifiAccessPoint, i);
                if (!strcmp(removed, ap->path)) {
                    g_array_remove_index(network->rows, i);
                    changed(network);
                    break;
                }
            }
            if (!strcmp(removed, network->selected.path) &&
                (network->operation == WIFI_LOOKUP || network->operation == WIFI_PASSWORD)) {
                finish(network, "Access point no longer available");
            }
        }
    }
    if (sd_bus_message_is_signal(message, NM, "DeviceRemoved")) {
        const char *device;
        if (sd_bus_message_read(message, "o", &device) > 0 && !strcmp(device, network->state.device)) {
            network->query = sd_bus_slot_unref(network->query);
            network->state.device[0] = '\0';
            g_array_set_size(network->rows, 0);
            scan_end(network);
            if (network->operation != WIFI_IDLE)
                finish(network, "Wireless device removed");
            else
                changed(network);
        }
    }
    if (sd_bus_message_is_signal(message, NM, "DeviceAdded") ||
        sd_bus_message_is_signal(message, NM, "DeviceRemoved") ||
        sd_bus_message_is_signal(message, NM_DEVICE, "StateChanged") ||
        sd_bus_message_is_signal(message, NM_ACTIVE, "StateChanged") ||
        sd_bus_message_is_signal(message, NM_WIFI, "AccessPointAdded") ||
        sd_bus_message_is_signal(message, NM_WIFI, "AccessPointRemoved") ||
        (sd_bus_message_is_signal(message, DBUS_PROPERTIES, "PropertiesChanged") && relevant_properties(message)))
        system_refresh(&network->endpoint);
    return 0;
}

static int radio_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->radio = sd_bus_slot_unref(network->radio);
    network->error = method_error(message, "Unable to change Wi-Fi radio");
    if (network->error) network->radio_pending = false;
    system_refresh(&network->endpoint);
    changed(network);
    return 0;
}

bool network_disconnected(const NetworkService *network)
{
    const WifiState *wifi = &network->state;
    if (!wifi->ready || !*wifi->device || !wifi->state) return false;
    return wifi->state != DEVICE_ACTIVATED && (wifi->state >= DEVICE_DISCONNECTED || !wifi->enabled);
}

void network_toggle(NetworkService *network)
{
    if (!network->state.ready || !network->state.hardware || !*network->state.device || network->radio_pending) return;
    network->error = NULL;
    network->radio_pending =
        system_call(&network->endpoint, &network->radio, NM_PATH, DBUS_PROPERTIES, "Set", radio_reply, network, 10000,
                    "ssv", NM, "WirelessEnabled", "b", !network->state.enabled);
    if (!network->radio_pending) network->error = "Unable to change Wi-Fi radio";
    changed(network);
}

static void scan_timeout(uint64_t, void *data)
{
    NetworkService *network = data;
    if (scan_end(network)) changed(network);
}

static int scan_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->scan = sd_bus_slot_unref(network->scan);
    if (sd_bus_message_is_method_error(message, NULL) && scan_end(network)) {
        network->error = method_error(message, "Scan unavailable; showing cached networks");
        changed(network);
    }
    system_refresh(&network->endpoint);
    return 0;
}

void network_scan(NetworkService *network)
{
    uint64_t now = g_get_monotonic_time() / 1000;
    if (!network->state.enabled || !network->state.hardware || !*network->state.device || network->scan ||
        network->scanning || (network->last_request && now - network->last_request < scan_interval))
        return;
    network->last_request = now;
    network->error = NULL;
    if (system_call(&network->endpoint, &network->scan, network->state.device, NM_WIFI, "RequestScan", scan_reply,
                    network, 10000, "a{sv}", 0)) {
        network->scanning = true;
        timer_start(&network->scan_timer, 12000, 0);
    } else
        network->error = "Unable to request scan";
    changed(network);
}

static void operation_timeout(uint64_t, void *data)
{
    NetworkService *network = data;
    finish(network, "Connection timed out");
    system_refresh(&network->endpoint);
}

static void start_operation(NetworkService *network, enum wifi_operation operation)
{
    network->operation = operation;
    timer_start(&network->operation_timer, connection_timeout, 0);
}

static int activation_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->action = sd_bus_slot_unref(network->action);
    const char *failure = method_error(message, "Connection request failed; check credentials");
    const char *path;
    if (!failure && network->operation == WIFI_CONNECT) {
        if (sd_bus_message_has_signature(message, "ooa{sv}") && sd_bus_message_read(message, "o", &path) <= 0)
            failure = "Invalid activation reply";
        if (!failure && (sd_bus_message_read(message, "o", &path) <= 0 || !system_path(network->target_active, path)))
            failure = "Invalid activation reply";
    }
    if (failure) finish(network, failure);
    system_refresh(&network->endpoint);
    return 0;
}

static void next_profile(NetworkService *network);

static int profile_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->action = sd_bus_slot_unref(network->action);
    bool ssid = false, wireless = false, incompatible = false;
    char auth[24] = "", security_ref[64] = "";
    if (sd_bus_message_enter_container(message, 'a', "{sa{sv}}") > 0) {
        while (sd_bus_message_enter_container(message, 'e', "sa{sv}") > 0) {
            const char *group, *key, *type;
            if (sd_bus_message_read(message, "s", &group) <= 0 ||
                sd_bus_message_enter_container(message, 'a', "{sv}") <= 0)
                break;
            int entry;
            while ((entry = system_property(message, &key, &type)) > 0) {
                int result;
                if (!strcmp(group, "802-11-wireless") && !strcmp(key, "ssid") && !strcmp(type, "ay")) {
                    const void *bytes;
                    size_t size;
                    result = sd_bus_message_enter_container(message, 'v', "ay");
                    if (result > 0) result = sd_bus_message_read_array(message, 'y', &bytes, &size);
                    if (result > 0) {
                        ssid = size == network->selected.length && !memcmp(bytes, network->selected.ssid, size);
                        result = sd_bus_message_exit_container(message);
                    }
                } else if (!strcmp(type, "s") &&
                           ((!strcmp(group, "802-11-wireless-security") && !strcmp(key, "key-mgmt")) ||
                            (!strcmp(group, "connection") && !strcmp(key, "type")) ||
                            (!strcmp(group, "802-11-wireless") && !strcmp(key, "security")))) {
                    const char *value;
                    result = sd_bus_message_read(message, "v", "s", &value);
                    if (result > 0) {
                        if (!strcmp(key, "type"))
                            wireless = !strcmp(value, "802-11-wireless");
                        else if (!strcmp(key, "security"))
                            g_strlcpy(security_ref, value, sizeof(security_ref));
                        else
                            g_strlcpy(auth, value, sizeof(auth));
                    }
                } else if (!strcmp(group, "connection") && !strcmp(key, "interface-name") && !strcmp(type, "s")) {
                    const char *value;
                    result = sd_bus_message_read(message, "v", "s", &value);
                    if (result > 0 && *value && strcmp(value, network->state.interface)) incompatible = true;
                } else if (!strcmp(group, "802-11-wireless") &&
                           (!strcmp(key, "bssid") || !strcmp(key, "mac-address")) && !strcmp(type, "ay")) {
                    const void *bytes;
                    size_t size;
                    result = sd_bus_message_enter_container(message, 'v', "ay");
                    if (result > 0) result = sd_bus_message_read_array(message, 'y', &bytes, &size);
                    if (result > 0) {
                        char address[18] = "";
                        if (size == 6) {
                            const uint8_t *mac = bytes;
                            snprintf(address, sizeof(address), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2],
                                     mac[3], mac[4], mac[5]);
                        }
                        if (size && (size != 6 ||
                                     g_ascii_strcasecmp(address, !strcmp(key, "bssid") ? network->selected.bssid
                                                                                       : network->state.permanent_mac)))
                            incompatible = true;
                        result = sd_bus_message_exit_container(message);
                    }
                } else
                    result = sd_bus_message_skip(message, "v");
                if (result < 0 || sd_bus_message_exit_container(message) < 0) {
                    entry = -1;
                    break;
                }
            }
            if (entry < 0 || sd_bus_message_exit_container(message) < 0 || sd_bus_message_exit_container(message) < 0)
                break;
        }
    }
    const WifiAccessPoint *ap = &network->selected;
    bool compatible = (!*auth && !*security_ref && network_auth(ap) == WIFI_OPEN) ||
                      (!strcmp(auth, "wpa-psk") && ((ap->wpa | ap->rsn) & AP_PSK)) ||
                      (!strcmp(auth, "sae") && (ap->rsn & AP_SAE));
    if (ssid && wireless && compatible && !incompatible) {
        const char *profile = g_array_index(network->profiles, ObjectPath, network->profile_index - 1);
        start_operation(network, WIFI_CONNECT);
        if (system_call(&network->endpoint, &network->action, NM_PATH, NM, "ActivateConnection", activation_reply,
                        network, connection_timeout, "ooo", profile, network->target_device, ap->path))
            changed(network);
        else
            finish(network, "Unable to activate saved connection");
    } else
        next_profile(network);
    return 0;
}

static bool valid_password(enum wifi_auth auth, const char *password)
{
    size_t length = strlen(password);
    if (auth == WIFI_SAE) return length >= 1 && length <= 63 && g_utf8_validate(password, length, NULL);
    if (auth != WIFI_PSK) return false;
    if (length == 64) {
        for (size_t i = 0; i < length; i++)
            if (!g_ascii_isxdigit(password[i])) return false;
        return true;
    }
    if (length < 8 || length > 63) return false;
    for (size_t i = 0; i < length; i++)
        if ((unsigned char)password[i] < 32 || (unsigned char)password[i] > 126) return false;
    return true;
}

static void add_connection(NetworkService *network, const char *password)
{
    const WifiAccessPoint *ap = &network->selected;
    enum wifi_auth auth = network_auth(ap);
    sd_bus_message *message = NULL;
    start_operation(network, WIFI_CONNECT);
    if (!network->endpoint.system->bus || !*network->endpoint.owner ||
        sd_bus_message_new_method_call(network->endpoint.system->bus, &message, network->endpoint.owner, NM_PATH, NM,
                                       "AddAndActivateConnection2") < 0)
        goto fail;
    sd_bus_message_sensitive(message);
    if (sd_bus_message_open_container(message, 'a', "{sa{sv}}") < 0 ||
        sd_bus_message_append(message, "{sa{sv}}", "connection", 2, "type", "s", "802-11-wireless", "autoconnect", "b",
                              0) < 0 ||
        sd_bus_message_open_container(message, 'e', "sa{sv}") < 0 ||
        sd_bus_message_append(message, "s", "802-11-wireless") < 0 ||
        sd_bus_message_open_container(message, 'a', "{sv}") < 0 ||
        sd_bus_message_open_container(message, 'e', "sv") < 0 || sd_bus_message_append(message, "s", "ssid") < 0 ||
        sd_bus_message_open_container(message, 'v', "ay") < 0 ||
        sd_bus_message_append_array(message, 'y', ap->ssid, ap->length) < 0 ||
        sd_bus_message_close_container(message) < 0 || sd_bus_message_close_container(message) < 0 ||
        sd_bus_message_append(message, "{sv}", "mode", "s", "infrastructure") < 0 ||
        sd_bus_message_close_container(message) < 0 || sd_bus_message_close_container(message) < 0)
        goto fail;
    network->credentials_attempt = auth != WIFI_OPEN;
    if (auth != WIFI_OPEN && sd_bus_message_append(message, "{sa{sv}}", "802-11-wireless-security", 2, "key-mgmt", "s",
                                                   auth == WIFI_SAE ? "sae" : "wpa-psk", "psk", "s", password) < 0)
        goto fail;
    if (sd_bus_message_close_container(message) < 0 ||
        sd_bus_message_append(message, "ooa{sv}", network->target_device, ap->path, 0) < 0 ||
        !system_send(&network->endpoint, &network->action, message, activation_reply, network, connection_timeout))
        goto fail;
    sd_bus_message_unref(message);
    network->error = NULL;
    changed(network);
    return;
fail:
    sd_bus_message_unref(message);
    finish(network, "Unable to request connection");
}

static void next_profile(NetworkService *network)
{
    while (network->profile_index < network->profiles->len) {
        const char *path = g_array_index(network->profiles, ObjectPath, network->profile_index++);
        if (system_call(&network->endpoint, &network->action, path, NM_PROFILE, "GetSettings", profile_reply, network,
                        3000, NULL))
            return;
    }
    enum wifi_auth auth = network_auth(&network->selected);
    if (auth == WIFI_OPEN)
        add_connection(network, NULL);
    else if (auth == WIFI_UNSUPPORTED)
        finish(network, "Unsupported Wi-Fi authentication");
    else {
        timer_stop(&network->operation_timer);
        network->operation = WIFI_PASSWORD;
        changed(network);
    }
}

static int profiles_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    NetworkService *network = data;
    network->action = sd_bus_slot_unref(network->action);
    if (!read_paths(message, network->profiles))
        finish(network, method_error(message, "Unable to read saved Wi-Fi profiles"));
    else {
        network->profile_index = 0;
        next_profile(network);
    }
    return 0;
}

void network_select(NetworkService *network, const char *path)
{
    if (network->operation != WIFI_IDLE || network->radio_pending || !network->state.enabled ||
        !network->state.hardware)
        return;
    for (unsigned i = 0; i < network->rows->len; i++) {
        const WifiAccessPoint *ap = &g_array_index(network->rows, WifiAccessPoint, i);
        if (strcmp(path, ap->path)) continue;
        network->selected = *ap;
        strcpy(network->target_device, network->state.device);
        network->error = NULL;
        bool sent;
        if (ap->connected) {
            strcpy(network->target_active, network->state.active);
            start_operation(network, WIFI_DISCONNECT);
            sent = *network->state.active &&
                   system_call(&network->endpoint, &network->action, NM_PATH, NM, "DeactivateConnection",
                               activation_reply, network, connection_timeout, "o", network->state.active);
        } else if (network->retry.length && same_network(ap, &network->retry) && network_auth(ap) != WIFI_UNSUPPORTED) {
            network->operation = WIFI_PASSWORD;
            changed(network);
            return;
        } else {
            start_operation(network, WIFI_LOOKUP);
            sent = system_call(&network->endpoint, &network->action, NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections",
                               profiles_reply, network, 5000, NULL);
        }
        if (sent)
            changed(network);
        else
            finish(network, "Unable to request connection change");
        return;
    }
}

void network_cancel_input(NetworkService *network)
{
    if (network->operation == WIFI_LOOKUP || network->operation == WIFI_PASSWORD) finish(network, NULL);
}

void network_submit(NetworkService *network, const char *password)
{
    if (network->operation != WIFI_PASSWORD) return;
    enum wifi_auth auth = network_auth(&network->selected);
    if (!valid_password(auth, password)) {
        network->error =
            auth == WIFI_SAE ? "Enter a 1–63 byte SAE password" : "Use 8–63 ASCII characters or 64 hex digits";
        changed(network);
        return;
    }
    add_connection(network, password);
}

void network_init(NetworkService *network, SystemBus *system)
{
    timer_init(&network->operation_timer, system->event, operation_timeout, network);
    timer_init(&network->scan_timer, system->event, scan_timeout, network);
    network->rows = g_array_new(false, false, sizeof(WifiAccessPoint));
    network->staged = g_array_new(false, false, sizeof(WifiAccessPoint));
    network->paths = g_array_new(false, false, sizeof(ObjectPath));
    network->profiles = g_array_new(false, false, sizeof(ObjectPath));
    network->endpoint = (SystemEndpoint){.system = system,
                                         .name = NM,
                                         .event = EVENT_NETWORK_CHANGED,
                                         .reset = reset,
                                         .refresh = refresh,
                                         .signal = on_signal};
    system_endpoint_init(&network->endpoint);
}

void network_destroy(NetworkService *network)
{
    system_endpoint_destroy(&network->endpoint);
    timer_destroy(&network->operation_timer);
    timer_destroy(&network->scan_timer);
    if (network->rows) g_array_unref(network->rows);
    if (network->staged) g_array_unref(network->staged);
    if (network->paths) g_array_unref(network->paths);
    if (network->profiles) g_array_unref(network->profiles);
}
