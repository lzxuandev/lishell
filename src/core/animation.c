#include "animation.h"

void animation_init(struct animation *self, uint32_t duration)
{
    *self = (struct animation){.duration = duration, .running = true};
}

void animation_update(struct animation *self, uint32_t time)
{
    if (!self->started) {
        self->start_time = time;
        self->started = true;
    }

    uint32_t elapsed = time - self->start_time;

    if (elapsed >= self->duration) {
        self->progress = 1;
        self->running = false;
        return;
    }
    double remaining = 1 - (double)elapsed / self->duration;
    self->progress = 1 - remaining * remaining * remaining;
}

void animation_destroy(struct animation *self)
{
    *self = (struct animation){0};
}

bool animation_get_running(const struct animation *self)
{
    return self->running;
}

double animation_lerp(const struct animation *self, double from, double to)
{
    return from + (to - from) * self->progress;
}
