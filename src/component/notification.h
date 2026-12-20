#ifndef COMPONENT_NOTIFICATION_H
#define COMPONENT_NOTIFICATION_H

#include "style.h"
#include <stdbool.h>

struct notification_component
{
    struct component_style style;
    char *text;
    struct icon_theme *theme;
    cairo_surface_t *icon;
    bool symbolic;
};

void notification_init(struct notification_component *self);
void notification_set_message(struct notification_component *self, const char *text, const char *icon,
                              const char *desktop_entry);
void notification_draw(const struct notification_component *self, cairo_t *cr, double width, double height);
void notification_destroy(struct notification_component *self);

#endif
