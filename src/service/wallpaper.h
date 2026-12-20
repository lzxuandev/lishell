#ifndef WALLPAPER_H
#define WALLPAPER_H

#include <cairo.h>
#include "core/load_job.h"

enum wallpaper_change
{
    WALLPAPER_SCANNED,
    WALLPAPER_CURRENT,
    WALLPAPER_PREVIEW,
    WALLPAPER_APPLIED,
    WALLPAPER_ERROR,
};

struct wallpaper_preview
{
    char *path;
    cairo_surface_t *image;
    uint64_t used;
};

struct wallpaper_store
{
    struct event *event;
    struct load_job scan;
    struct load_job query;
    bool ignore_query;
    struct load_job decode;
    struct load_job apply;
    GPtrArray *catalog;
    GPtrArray *paths;
    char *query_text;
    char *current;
    const char *error;
    struct wallpaper_preview *cache[16];
    uint64_t sequence;
    int center;
    void (*changed)(void *data, enum wallpaper_change change);
    void *data;
};

void wallpaper_store_init(struct wallpaper_store *store, struct event *event,
                          void (*changed)(void *, enum wallpaper_change), void *data);
void wallpaper_store_update(struct wallpaper_store *store);
void wallpaper_store_destroy(struct wallpaper_store *store);
void wallpaper_store_set_query(struct wallpaper_store *store, const char *query);
int wallpaper_count(const struct wallpaper_store *store);
int wallpaper_current(const struct wallpaper_store *store);
GHashTable *wallpaper_query_outputs(void);
const char *wallpaper_path(const struct wallpaper_store *store, int index);
const struct wallpaper_preview *wallpaper_preview(const struct wallpaper_store *store, int index);
void wallpaper_prepare(struct wallpaper_store *store, int center);
void wallpaper_store_apply(struct wallpaper_store *store, int index);

#endif
