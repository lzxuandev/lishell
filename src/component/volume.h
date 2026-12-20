#ifndef COMPONENT_VOLUME_H
#define COMPONENT_VOLUME_H

#include "style.h"
#include "core/animation.h"
#include "core/timer.h"
#include "backend/surface.h"

struct volume_component
{
    struct animation fill;
    double start, progress, target;
    int percent;
    bool muted;
    char *pending;
    struct surface overlay;
    struct timer timer;
    struct animation motion;
    double compact_width, opacity, from, scroll_remainder;
    bool visible;
    void (*on_visibility)(void *, bool);
    bool (*on_audio_changed)(void *);
    void *data;
};

void volume_init(struct volume_component *self, struct event *event, struct wayland *wayland, int margin,
                 double compact_width, void (*on_visibility)(void *, bool), bool (*on_audio_changed)(void *), void *data);
void volume_update(struct volume_component *self, uint32_t time);
void volume_destroy(struct volume_component *self);

void volume_set_visible(struct volume_component *self, bool visible);
void volume_request(struct volume_component *self, const char *argument);
void volume_scroll(struct volume_component *self, double delta, bool discrete);
void volume_draw(const struct volume_component *self, cairo_t *cr, double width, double height);

#endif
