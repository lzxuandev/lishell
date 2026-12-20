#ifndef COMPONENT_WORKSPACE_H
#define COMPONENT_WORKSPACE_H

#include "core/animation.h"
#include "style.h"

enum
{
    WORKSPACE_COUNT = 5
};

struct workspace_component
{
    struct animation animation;
    int active;
    double start[WORKSPACE_COUNT];
    double width[WORKSPACE_COUNT];
    char label[256];
};

void workspace_init(struct workspace_component *self, const char *name);
void workspace_update(struct workspace_component *self, uint32_t time);
void workspace_destroy(struct workspace_component *self);

void workspace_set_active(struct workspace_component *self, const char *name, bool animate);
const struct component_style *workspace_get_style(void);
int workspace_get_active(const struct workspace_component *self);
const char *workspace_get_label(const struct workspace_component *self);
bool workspace_get_animating(const struct workspace_component *self);
int workspace_get_hit(const struct workspace_component *self, double width, double center_y, double x, double y);
void workspace_draw(const struct workspace_component *self, cairo_t *cr, double width, double height);
void workspace_draw_dots(const struct workspace_component *self, cairo_t *cr, double width, double center_y);

#endif
