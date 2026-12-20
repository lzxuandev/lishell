#ifndef SERVICE_CLIPBOARD_H
#define SERVICE_CLIPBOARD_H

#include "core/load_job.h"
#include "core/timer.h"

#include <cairo.h>
#include <gio/gio.h>
#include <stdbool.h>

struct clipboard
{
    struct event *event;
    struct load_job job, thumbnail_job;
    struct timer timeout, thumbnail_timeout;
    GCancellable *cancel, *thumbnail_cancel;
    int thumbnail_index, thumbnail_count;
    uint64_t thumbnail_clock;
    GPtrArray *entries;
    const char *status;
    bool active, discard, thumbnail_discard;
    void (*changed)(void *, bool copied);
    void *data;
};

void clipboard_init(struct clipboard *self, struct event *event, void (*changed)(void *, bool), void *data);
void clipboard_destroy(struct clipboard *self);
void clipboard_close(struct clipboard *self);
void clipboard_open(struct clipboard *self);
void clipboard_copy(struct clipboard *self, int index);
void clipboard_copy_text(struct clipboard *self, const char *text);
const char *clipboard_preview(const struct clipboard *self, int index);
bool clipboard_is_image(const struct clipboard *self, int index);
cairo_surface_t *clipboard_thumbnail(struct clipboard *self, int index);

#endif
