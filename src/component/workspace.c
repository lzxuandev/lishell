#include "workspace.h"
#include "core/draw.h"

#include <stdio.h>
#include <string.h>

static const struct component_style style = {
    .width = 200,
    .height = 34,
    .radius = 18,
    .background = {0, 0, 0},
};

enum
{
    DOT_SIZE = 6,
    DOT_GAP = 5,
    ACTIVE_WIDTH = 18
};

static double target_width(const struct workspace_component *self, int index)
{
    return index + 1 == workspace_get_active(self) ? ACTIVE_WIDTH : DOT_SIZE;
}

static double dot_left(const struct workspace_component *self, int index, double width)
{
    double right = width - 24;
    for (int i = WORKSPACE_COUNT - 1; i > index; i--) right -= self->width[i] + DOT_GAP;
    return right - self->width[index];
}

void workspace_init(struct workspace_component *self, const char *name)
{
    *self = (struct workspace_component){0};
    workspace_set_active(self, name, false);
}

void workspace_update(struct workspace_component *self, uint32_t time)
{
    if (!workspace_get_animating(self)) return;
    animation_update(&self->animation, time);
    for (int i = 0; i < WORKSPACE_COUNT; i++) {
        self->width[i] = animation_lerp(&self->animation, self->start[i], target_width(self, i));
    }
}

void workspace_destroy(struct workspace_component *self)
{
    *self = (struct workspace_component){0};
}

void workspace_set_active(struct workspace_component *self, const char *name, bool animate)
{
    snprintf(self->label, sizeof(self->label), "Workspace %s", name ? name : "—");
    int active = 0;
    if (name && name[0] >= '1' && name[0] <= '0' + WORKSPACE_COUNT && !name[1]) active = name[0] - '0';
    if (animate && active == self->active) return;
    self->active = active;
    if (animate) {
        memcpy(self->start, self->width, sizeof(self->width));
        animation_init(&self->animation, 350);
    } else {
        animation_destroy(&self->animation);
        for (int i = 0; i < WORKSPACE_COUNT; i++) self->width[i] = target_width(self, i);
    }
}

const struct component_style *workspace_get_style(void)
{
    return &style;
}

int workspace_get_active(const struct workspace_component *self)
{
    return self->active;
}

const char *workspace_get_label(const struct workspace_component *self)
{
    return self->label;
}

bool workspace_get_animating(const struct workspace_component *self)
{
    return animation_get_running(&self->animation);
}

int workspace_get_hit(const struct workspace_component *self, double width, double center_y, double x, double y)
{
    if (y < center_y - DOT_SIZE || y >= center_y + DOT_SIZE) return 0;
    for (int i = 0; i < WORKSPACE_COUNT; i++) {
        double left = dot_left(self, i, width);
        if (left < width / 2) continue;
        if (x >= left - DOT_GAP / 2.0 && x < left + self->width[i] + DOT_GAP / 2.0) return i + 1;
    }
    return 0;
}

void workspace_draw(const struct workspace_component *self, cairo_t *cr, double width, double height)
{
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_label(cr, workspace_get_label(self), "Inter Bold 15px", 8, 0, width - 16, MIN(height, style.height),
               PANGO_ALIGN_CENTER);
}

void workspace_draw_dots(const struct workspace_component *self, cairo_t *cr, double width, double center_y)
{
    for (int i = 0; i < WORKSPACE_COUNT; i++) {
        double left = dot_left(self, i, width);
        if (left < width / 2) continue;
        double shade = i + 1 == self->active ? 0.8 : 0.267;
        cairo_set_source_rgb(cr, shade, shade, shade);
        draw_rounded_rect(cr, left, center_y - DOT_SIZE / 2, self->width[i], DOT_SIZE, DOT_SIZE / 2);
        cairo_fill(cr);
    }
}
