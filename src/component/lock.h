#ifndef COMPONENT_LOCK_H
#define COMPONENT_LOCK_H

#include "backend/session.h"
#include "core/animation.h"
#include "core/timer.h"
#include "service/auth.h"

struct input;
struct lock_screen
{
    struct session session;
    struct auth auth;
    struct timer clear, clock;
    uint32_t unlock_start;
    char time[6];
    struct animation motion;
    GArray *dots;
    double width, from, target;
    struct load_job wallpaper;
    GHashTable *images;
    bool failed, authenticated;
};

bool lock_init(struct lock_screen *self, struct wayland *wayland, struct event *event, struct input *input);
void lock_update(struct lock_screen *self);
void lock_destroy(struct lock_screen *self);

#endif
