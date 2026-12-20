#ifndef LISHELL_BATTERY_H
#define LISHELL_BATTERY_H

#include "system_bus.h"

typedef struct
{
    SystemEndpoint endpoint;
    sd_bus_slot *query;
    char path[SYSTEM_PATH_SIZE];
    double percentage;
    uint32_t state;
    bool present, refresh_pending;
} BatteryService;

void battery_init(BatteryService *battery, SystemBus *system);
void battery_destroy(BatteryService *battery);

#endif
