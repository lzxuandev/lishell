#ifndef SERVICE_CAPTURE_H
#define SERVICE_CAPTURE_H

#include "core/load_job.h"
#include <gio/gio.h>

enum capture_action
{
    CAP_RECT,
    CAP_FREE,
    CAP_WINDOW,
    CAP_FULL,
    CAP_REGION,
    CAP_RECORD,
    CAP_OCR,
    CAP_PICKER,
    CAP_ACTIONS
};

struct capture_point
{
    double x, y;
};

struct capture_service
{
    struct event *event;
    struct load_job job;
    GCancellable *cancel;
    GSubprocess *recorder;
    gint64 started;
    bool available[CAP_ACTIONS], can_audio, audio, copy;
    enum capture_action action;
    GArray *points;
    int width, height;
    char notice[64];
    bool error;
    void (*changed)(void *);
    void *data;
};

void capture_service_init(struct capture_service *self, struct event *event, void (*changed)(void *), void *data);
void capture_service_update(struct capture_service *self, enum capture_action action);
void capture_service_destroy(struct capture_service *self);
void capture_service_stop(struct capture_service *self);

#endif
