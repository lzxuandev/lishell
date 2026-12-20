#ifndef COMPONENT_CLOCK_H
#define COMPONENT_CLOCK_H

#include "core/timer.h"
#include "style.h"

struct clock_component
{
    struct timer timer;
    char time[16];
    char date[64];
    void (*on_changed)(void *data);
    void *data;
};

void clock_init(struct clock_component *clock, struct event *event);
void clock_update(struct clock_component *clock);
void clock_destroy(struct clock_component *clock);

void clock_set_listener(struct clock_component *clock, void (*changed)(void *), void *data);
const struct component_style *clock_get_style(void);
const char *clock_get_time(const struct clock_component *clock);
const char *clock_get_date(const struct clock_component *clock);

void clock_draw(const struct clock_component *clock, cairo_t *cr, double width, double height);

#endif
