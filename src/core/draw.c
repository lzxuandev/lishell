#include "draw.h"
#include <math.h>

void draw_rounded_rect(cairo_t *cr, double x, double y, double width, double height, double radius)
{
    radius = fmax(0, fmin(radius, fmin(width, height) / 2));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + width - radius, y + radius, radius, -M_PI / 2, 0);
    cairo_arc(cr, x + width - radius, y + height - radius, radius, 0, M_PI / 2);
    cairo_arc(cr, x + radius, y + height - radius, radius, M_PI / 2, M_PI);
    cairo_arc(cr, x + radius, y + radius, radius, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

void draw_cover(cairo_t *cr, cairo_surface_t *cover, double x, double y, double size, double radius)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    draw_rounded_rect(cr, 0, 0, size, size, radius);
    cairo_clip(cr);
    if (cover) {
        int w = cairo_image_surface_get_width(cover);
        int h = cairo_image_surface_get_height(cover);
        double scale = size / fmin(w, h);
        cairo_translate(cr, (size - w * scale) / 2, (size - h * scale) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, cover, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
    } else {
        cairo_set_source_rgba(cr, 0.867, 0.867, 0.867, 0.15);
        cairo_paint(cr);
        cairo_scale(cr, size, size);
        cairo_set_source_rgba(cr, 0.867, 0.867, 0.867, 0.8);
        cairo_move_to(cr, 0.49, 0.64);
        cairo_line_to(cr, 0.49, 0.30);
        cairo_line_to(cr, 0.71, 0.25);
        cairo_set_line_width(cr, 0.065);
        cairo_stroke(cr);
        cairo_arc(cr, 0.40, 0.65, 0.095, 0, 2 * M_PI);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

PangoLayout *draw_text_layout(cairo_t *cr, const char *text, const char *font)
{
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *description = pango_font_description_from_string(font);
    pango_layout_set_font_description(layout, description);
    pango_font_description_free(description);
    PangoAttrList *attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes, pango_attr_font_features_new("tnum=1"));
    pango_layout_set_attributes(layout, attributes);
    pango_attr_list_unref(attributes);
    char *valid = g_utf8_make_valid(text, -1);
    pango_layout_set_text(layout, valid, -1);
    g_free(valid);
    return layout;
}

void draw_label(cairo_t *cr, const char *text, const char *font, double x, double y, double width, double height,
                PangoAlignment alignment)
{
    if (width <= 0) return;
    PangoLayout *layout = draw_text_layout(cr, text, font);
    pango_layout_set_single_paragraph_mode(layout, true);
    pango_layout_set_alignment(layout, alignment);
    pango_layout_set_width(layout, width * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    int text_height;
    pango_layout_get_pixel_size(layout, NULL, &text_height);
    cairo_move_to(cr, x, y + (height - text_height) / 2);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}
