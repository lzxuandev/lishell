#ifndef IPC_H
#define IPC_H

#include "event.h"

enum ipc_command
{
    IPC_NONE,
    IPC_HOME,
    IPC_LAUNCHER,
    IPC_WALLPAPER,
    IPC_MUSIC,
    IPC_CLOCK,
    IPC_WORKSPACE,
    IPC_VOLUME,
    IPC_CAPTURE,
    IPC_POWER,
    IPC_CONTROL,
};

struct ipc_request
{
    uint8_t command;
    char argument[12];
};

typedef void (*ipc_listener)(void *data, const struct ipc_request *request);

struct ipc
{
    bool owner;
    struct event *event;
    struct event_subscriber subscriber;
    ipc_listener activate;
    void *data;
};

bool ipc_parse(struct ipc_request *request, int argc, char **argv);
int ipc_init(struct ipc *ipc, const struct ipc_request *request);
void ipc_update(struct ipc *ipc);
void ipc_destroy(struct ipc *ipc);
void ipc_set_listener(struct ipc *ipc, struct event *event, ipc_listener activate, void *data);

#endif
