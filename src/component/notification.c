#include "notification.h"
#include "clock.h"
#include "core/draw.h"
#include "core/image.h"
#include "service/icon_theme.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

static const char font[] = "Inter Bold 15px";
enum { notification_width = 320, padding = 16, icon_size = 18, gap = 8, icon_pixels = 2 * icon_size };

void notification_init(struct notification_component *self)
{
    *self = (struct notification_component){.style = *clock_get_style()};
    self->style.width = notification_width;
}

static cairo_surface_t *load_icon(struct notification_component *self, const char *icon, const char *desktop_entry)
{
    if (*icon) {
        if (g_path_is_absolute(icon) || g_str_has_prefix(icon, "file://")) {
            g_autofree char *local = g_filename_from_uri(icon, NULL, NULL);
            const char *path = local ? local : icon;
            GStatBuf info;
            if (g_path_is_absolute(path) && g_stat(path, &info) == 0 && S_ISREG(info.st_mode) &&
                info.st_size > 0 && info.st_size <= 8 * 1024 * 1024) {
                cairo_surface_t *image = image_load_file(path, icon_pixels);
                if (image) {
                    self->symbolic = g_str_has_suffix(path, "-symbolic.svg") || g_str_has_suffix(path, "-symbolic.png");
                    return image;
                }
            }
        } else {
            if (!self->theme) self->theme = icon_theme_create("");
            g_autoptr(GIcon) named = g_themed_icon_new(icon);
            cairo_surface_t *image = icon_theme_load(self->theme, named, icon_pixels);
            self->symbolic = g_str_has_suffix(icon, "-symbolic");
            if (image) return image;
            if (!self->symbolic) {
                g_autofree char *name = g_strconcat(icon, "-symbolic", NULL);
                g_themed_icon_prepend_name(G_THEMED_ICON(named), name);
                image = icon_theme_load(self->theme, named, icon_pixels);
                if (image) {
                    self->symbolic = true;
                    return image;
                }
            }
        }
    }
    if (*desktop_entry && !strchr(desktop_entry, '/')) {
        g_autofree char *id = g_str_has_suffix(desktop_entry, ".desktop") ? g_strdup(desktop_entry)
                                                                        : g_strconcat(desktop_entry, ".desktop", NULL);
        g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new(id);
        if (app) {
            GIcon *app_icon = g_app_info_get_icon(G_APP_INFO(app));
            if (app_icon) {
                if (!self->theme) self->theme = icon_theme_create("");
                self->symbolic = G_IS_THEMED_ICON(app_icon) &&
                                 g_str_has_suffix(g_themed_icon_get_names(G_THEMED_ICON(app_icon))[0], "-symbolic");
                return icon_theme_load(self->theme, app_icon, icon_pixels);
            }
        }
    }
    return NULL;
}

void notification_set_message(struct notification_component *self, const char *text, const char *icon,
                              const char *desktop_entry)
{
    g_free(self->text);
    self->text = g_strdup(text);
    if (self->icon) cairo_surface_destroy(self->icon);
    self->symbolic = false;
    self->icon = load_icon(self, icon, desktop_entry);
}

static void draw_icon(cairo_t *cr, cairo_surface_t *icon, bool symbolic, double x, double y)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    if (icon) {
        int width = cairo_image_surface_get_width(icon), height = cairo_image_surface_get_height(icon);
        double scale = icon_size / fmax(width, height);
        cairo_translate(cr, (icon_size - width * scale) / 2, (icon_size - height * scale) / 2);
        cairo_scale(cr, scale, scale);
        if (symbolic)
            cairo_mask_surface(cr, icon, 0, 0);
        else {
            cairo_set_source_surface(cr, icon, 0, 0);
            cairo_paint(cr);
        }
    } else {
        cairo_set_line_width(cr, 1.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, 3, 13);
        cairo_curve_to(cr, 5, 11, 5, 10, 5, 7);
        cairo_curve_to(cr, 5, 2, 13, 2, 13, 7);
        cairo_curve_to(cr, 13, 10, 13, 11, 15, 13);
        cairo_close_path(cr);
        cairo_move_to(cr, 7, 15);
        cairo_curve_to(cr, 8, 16.5, 10, 16.5, 11, 15);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

void notification_draw(const struct notification_component *self, cairo_t *cr, double width, double height)
{
    double available = width - 2 * padding - icon_size - gap;
    if (!self->text || available <= 0) return;

    g_autoptr(PangoLayout) label = draw_text_layout(cr, self->text, font);
    pango_layout_set_single_paragraph_mode(label, true);
    int text_width, text_height;
    pango_layout_get_pixel_size(label, &text_width, &text_height);
    if (text_width > available) {
        pango_layout_set_width(label, available * PANGO_SCALE);
        pango_layout_set_ellipsize(label, PANGO_ELLIPSIZE_END);
        pango_layout_get_pixel_size(label, NULL, &text_height);
    }
    double x = (width - icon_size - gap - fmin(text_width, available)) / 2;

    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_icon(cr, self->icon, self->symbolic, x, (height - icon_size) / 2);
    cairo_move_to(cr, x + icon_size + gap, (height - text_height) / 2);
    pango_cairo_show_layout(cr, label);
}

void notification_destroy(struct notification_component *self)
{
    g_clear_pointer(&self->text, g_free);
    g_clear_pointer(&self->icon, cairo_surface_destroy);
    g_clear_pointer(&self->theme, icon_theme_destroy);
}
