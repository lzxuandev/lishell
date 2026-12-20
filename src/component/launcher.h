#ifndef COMPONENT_LAUNCHER_H
#define COMPONENT_LAUNCHER_H

#include "style.h"
#include "core/animation.h"
#include "service/applications.h"
#include "service/calculator.h"
#include "service/clipboard.h"

enum launcher_mode { LAUNCHER_APPS, LAUNCHER_COMMANDS, LAUNCHER_CLIPBOARD, LAUNCHER_CALCULATOR };

struct launcher_panel
{
    struct applications apps;
    struct clipboard clipboard;
    struct animation selection, resize;
    enum launcher_mode mode, commands[2];
    int command_count;
    GString *query, *expression;
    enum calculator_status calculation;
    char result[64];
    int caret, expression_caret, selected;
    double scroll, from, position;
    double height, height_from, height_target;
    bool failed;
};

void launcher_init(struct launcher_panel *self, struct event *event, void (*changed)(void *, bool), void *data);
void launcher_update(struct launcher_panel *self, uint32_t time);
void launcher_destroy(struct launcher_panel *self);

const struct component_style *launcher_get_style(void);
void launcher_open(struct launcher_panel *self);
void launcher_close(struct launcher_panel *self);
int launcher_hit(const struct launcher_panel *self, double width, double height, double x, double y);
bool launcher_hover(struct launcher_panel *self, int hit);
bool launcher_activate(struct launcher_panel *self, int hit);
void launcher_scroll(struct launcher_panel *self, double delta, bool discrete);
bool launcher_key(struct launcher_panel *self, uint32_t sym, const char *text);
void launcher_draw(struct launcher_panel *self, cairo_t *cr, double width, double height);

#endif
