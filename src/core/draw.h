#ifndef DRAW_H
#define DRAW_H

#include <pango/pangocairo.h>

void draw_cover(cairo_t *cr, cairo_surface_t *cover, double x, double y, double size, double radius);
void draw_rounded_rect(cairo_t *cr, double x, double y, double width, double height, double radius);
PangoLayout *draw_text_layout(cairo_t *cr, const char *text, const char *font);
void draw_label(cairo_t *cr, const char *text, const char *font, double x, double y, double width, double height,
                PangoAlignment alignment);

#endif
