#ifndef SERVICE_AUTH_H
#define SERVICE_AUTH_H

#include "core/load_job.h"

struct auth
{
    struct event *event;
    struct load_job job;
    char *user, *secret;
    size_t length, count;
    void (*finished)(void *, bool);
    void *data;
};

bool auth_init(struct auth *self, struct event *event, void (*finished)(void *, bool), void *data);
void auth_update(struct auth *self);
void auth_destroy(struct auth *self);
void auth_clear(struct auth *self);
void auth_append(struct auth *self, const char *text);
void auth_backspace(struct auth *self);

#endif
