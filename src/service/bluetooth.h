#ifndef LISHELL_BLUETOOTH_H
#define LISHELL_BLUETOOTH_H

#include "system_bus.h"
#include <glib.h>

enum bluetooth_auth
{
    BT_AUTH_NONE,
    BT_AUTH_PIN,
    BT_AUTH_PASSKEY,
    BT_AUTH_CONFIRM,
    BT_AUTH_AUTHORIZE,
    BT_AUTH_DISPLAY
};
enum bluetooth_operation
{
    BT_IDLE,
    BT_PAIR,
    BT_CONNECT,
    BT_DISCONNECT,
    BT_FORGET
};

typedef struct
{
    char path[SYSTEM_PATH_SIZE], adapter[SYSTEM_PATH_SIZE], label[128], icon[48];
    bool paired, connected;
} BluetoothDevice;

typedef struct
{
    SystemEndpoint endpoint;
    struct timer pairing_timer;
    GArray *devices;
    char adapter[SYSTEM_PATH_SIZE], discovery_path[SYSTEM_PATH_SIZE], selected[SYSTEM_PATH_SIZE];
    sd_bus_slot *query, *radio, *discovery, *action, *agent, *registration;
    sd_bus_message *prompt;
    uint64_t auth_serial;
    bool powered, discovering, radio_pending, refresh_pending, wants_discovery, discovery_owned, discovery_blocked;
    bool registered, registration_tried;
    enum bluetooth_operation operation;
    enum bluetooth_auth auth;
    char code[17];
    const char *error;
} BluetoothService;

void bluetooth_init(BluetoothService *bluetooth, SystemBus *system);
void bluetooth_destroy(BluetoothService *bluetooth);
void bluetooth_toggle(BluetoothService *bluetooth);
void bluetooth_discovery(BluetoothService *bluetooth, bool enable, bool retry);
void bluetooth_select(BluetoothService *bluetooth, const char *path, bool forget);
void bluetooth_cancel_pairing(BluetoothService *bluetooth);
void bluetooth_authorize(BluetoothService *bluetooth, const char *code);

#endif
