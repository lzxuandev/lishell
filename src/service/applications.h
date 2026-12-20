#ifndef SERVICE_APPLICATIONS_H
#define SERVICE_APPLICATIONS_H

#include "icon_theme.h"
#include <stdbool.h>

struct applications
{
    GPtrArray *entries, *matches;
    struct icon_theme *theme;
    GKeyFile *history;
    char *path;
};

void applications_init(struct applications *self);
void applications_update(struct applications *self);
void applications_destroy(struct applications *self);

void applications_search(struct applications *self, const char *text);
int applications_get_count(const struct applications *self);
const char *applications_get_name(const struct applications *self, int index);
cairo_surface_t *applications_get_icon(struct applications *self, int index, int pixels);
bool applications_launch(struct applications *self, int index);

#endif
