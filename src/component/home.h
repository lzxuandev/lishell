#ifndef COMPONENT_HOME_H
#define COMPONENT_HOME_H

#include "clock.h"
#include "workspace.h"
#include "style.h"

enum
{
    HOME_CLOCK = -2,
    HOME_MEDIA = -1
};

struct home
{
    const struct playback *player;
    const struct clock_component *clock;
    struct workspace_component workspace;
};

void home_init(struct home *self, const struct clock_component *clock, const char *workspace,
               const struct playback *player);
void home_update(struct home *self, uint32_t time);
void home_destroy(struct home *self);

void home_set_workspace(struct home *self, const char *name, bool animate);
const struct component_style *home_get_style(void);
const struct workspace_component *home_get_workspace(const struct home *self);
int home_get_hit(const struct home *self, double width, double height, double x, double y);
void home_draw(const struct home *self, cairo_t *cr, double width, double height);

#endif
