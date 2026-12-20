#include "style.h"
#include "core/draw.h"

struct component_style component_blend_styles(const struct component_style *const styles[], const double weights[],
                                              int count)
{
    struct component_style result = {0};
    for (int i = 0; i < count; i++) {
        const struct component_style *style = styles[i];

        double weight = weights[i];
        result.width += style->width * weight;
        result.height += style->height * weight;
        result.radius += style->radius * weight;

        result.background.r += style->background.r * weight;
        result.background.g += style->background.g * weight;
        result.background.b += style->background.b * weight;
    }
    return result;
}

void component_draw_frame(cairo_t *cr, const struct component_style *style)
{
    double width = style->width;
    double height = style->height;
    double radius = style->radius;

    struct component_color bg = style->background;

    draw_rounded_rect(cr, 0, 0, width, height, radius);
    cairo_set_source_rgb(cr, bg.r, bg.g, bg.b);
    cairo_fill(cr);

    draw_rounded_rect(cr, 0.5, 0.5, width - 1, height - 1, radius - 0.5);
    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.1);
    cairo_stroke(cr);

    draw_rounded_rect(cr, 0, 0, width, height, radius);
    cairo_clip(cr);
}
