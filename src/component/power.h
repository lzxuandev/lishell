#ifndef COMPONENT_POWER_H
#define COMPONENT_POWER_H

#include "style.h"
#include "core/animation.h"
#include "core/timer.h"
#include "service/power.h"

struct power_panel
{
    struct power_service service;
    struct animation motion;
    struct timer timer;
    double from[POWER_ACTION_COUNT], highlight[POWER_ACTION_COUNT];
    enum power_action selected;
    char uptime[48];
    const char *error;
    bool restore;
    void (*redraw)(void *);
    void (*finished)(void *, bool);
    void *data;
};

void power_init(struct power_panel *self, struct event *event, void (*redraw)(void *), void (*finished)(void *, bool),
                void *data);
void power_update(struct power_panel *self, uint32_t time);
void power_destroy(struct power_panel *self);

const struct component_style *power_get_style(void);
void power_open(struct power_panel *self);
void power_close(struct power_panel *self);
int power_hit(const struct power_panel *self, double width, double height, double x, double y);
bool power_hover(struct power_panel *self, int hit);
bool power_activate(struct power_panel *self, int hit);
bool power_key(struct power_panel *self, uint32_t sym);
void power_draw(const struct power_panel *self, cairo_t *cr, double width, double height);

#endif
