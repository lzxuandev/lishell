#ifndef LISHELL_ICON_THEME_H
#define LISHELL_ICON_THEME_H

#include <cairo.h>
#include <gio/gio.h>

struct icon_theme;
struct icon_theme *icon_theme_create(const char *name);
void icon_theme_destroy(struct icon_theme *theme);
cairo_surface_t *icon_theme_load(const struct icon_theme *theme, GIcon *icon, int pixels);

#endif
