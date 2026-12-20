#ifndef LISHELL_NETWORK_H
#define LISHELL_NETWORK_H

#include "system_bus.h"
#include <glib.h>

enum wifi_auth
{
    WIFI_OPEN,
    WIFI_PSK,
    WIFI_SAE,
    WIFI_UNSUPPORTED
};
enum wifi_operation
{
    WIFI_IDLE,
    WIFI_LOOKUP,
    WIFI_PASSWORD,
    WIFI_CONNECT,
    WIFI_DISCONNECT
};

typedef struct
{
    char path[SYSTEM_PATH_SIZE], label[128], bssid[18];
    uint8_t ssid[32], length, strength;
    uint32_t flags, wpa, rsn;
    bool connected;
} WifiAccessPoint;

typedef struct
{
    char device[SYSTEM_PATH_SIZE], access_point[SYSTEM_PATH_SIZE], active[SYSTEM_PATH_SIZE];
    char interface[64], permanent_mac[18];
    uint32_t state;
    bool enabled, hardware, ready;
    int64_t last_scan;
} WifiState;

typedef struct
{
    SystemEndpoint endpoint;
    struct timer scan_timer, operation_timer;
    WifiState state, next;
    GArray *rows, *staged, *paths, *profiles;
    unsigned index, profile_index;
    unsigned device_rank;
    bool refresh_pending;
    sd_bus_slot *query, *radio, *scan, *action;
    uint64_t last_request;
    bool scanning, radio_pending, credentials_attempt;
    enum wifi_operation operation;
    WifiAccessPoint selected, retry;
    char target_device[SYSTEM_PATH_SIZE], target_active[SYSTEM_PATH_SIZE];
    const char *error;
} NetworkService;

void network_init(NetworkService *network, SystemBus *system);
void network_destroy(NetworkService *network);
bool network_disconnected(const NetworkService *network);
void network_toggle(NetworkService *network);
void network_scan(NetworkService *network);
void network_select(NetworkService *network, const char *path);
void network_cancel_input(NetworkService *network);
void network_submit(NetworkService *network, const char *password);
enum wifi_auth network_auth(const WifiAccessPoint *point);

#endif
