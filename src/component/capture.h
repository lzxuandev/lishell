#ifndef COMPONENT_CAPTURE_H
#define COMPONENT_CAPTURE_H

#include "style.h"
#include "backend/surface.h"
#include "core/animation.h"
#include "core/timer.h"
#include "service/capture.h"

enum capture_phase
{
    CAP_IDLE,
    CAP_HIDE,
    CAP_READY,
    CAP_SELECT,
    CAP_WORKING,
    CAP_RECORDING
};

struct capture_panel
{
    struct capture_service service;
    struct surface selection;
    struct wayland *wayland;
    struct component_style style;
    struct animation motion;
    struct timer tick;
    double from, target;
    bool video, drawing;
    enum capture_action action;
    enum capture_phase phase;
    void (*changed)(void *);
    void *data;
};

void capture_init(struct capture_panel *self, struct event *event, struct wayland *wayland, void (*changed)(void *),
                  void *data);
void capture_update(struct capture_panel *self, uint32_t time);
void capture_destroy(struct capture_panel *self);

const struct component_style *capture_get_style(const struct capture_panel *self);
const struct component_style *capture_get_record_style(void);
const struct component_style *capture_get_notice_style(void);
int capture_hit(const struct capture_panel *self, double width, double x, double y);
bool capture_activate(struct capture_panel *self, int hit);
void capture_select(struct capture_panel *self, double x, double y, bool pressed);
void capture_drag(struct capture_panel *self, double x, double y);
void capture_cancel(struct capture_panel *self);
void capture_draw(const struct capture_panel *self, cairo_t *cr, double width);
void capture_draw_record(const struct capture_panel *self, cairo_t *cr);
void capture_draw_notice(const struct capture_panel *self, cairo_t *cr, double width);

#endif
