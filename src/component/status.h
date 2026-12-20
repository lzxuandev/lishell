#ifndef COMPONENT_STATUS_H
#define COMPONENT_STATUS_H

#include "backend/surface.h"
#include "core/animation.h"
#include "service/devices.h"

struct status_component
{
    struct surface surface;
    struct devices *devices;
    struct device_listener listener;
    struct animation motion;
    struct
    {
        bool visible;
        double from, scale;
    } items[3];
    int percentage;
};

void status_init(struct status_component *self, struct wayland *wayland, struct devices *devices);
void status_destroy(struct status_component *self);

#endif
