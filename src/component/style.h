#ifndef COMPONENT_STYLE_H
#define COMPONENT_STYLE_H

#include <cairo.h>

struct component_color
{
    double r, g, b;
};

struct component_style
{
    double width, height, radius;
    double max_height; /* Reserved surface height for expandable panels. */
    struct component_color background;
};

struct component_style component_blend_styles(const struct component_style *const styles[], const double weights[],
                                              int count);
void component_draw_frame(cairo_t *cr, const struct component_style *style);

#endif
