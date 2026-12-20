#ifndef ANIMATION_H
#define ANIMATION_H

#include <stdbool.h>
#include <stdint.h>

struct animation
{
    uint32_t start_time;
    uint32_t duration;
    double progress;
    bool running;
    bool started;
};

void animation_init(struct animation *self, uint32_t duration);
void animation_update(struct animation *self, uint32_t time);
void animation_destroy(struct animation *self);

bool animation_get_running(const struct animation *self);
double animation_lerp(const struct animation *self, double from, double to);

#endif
