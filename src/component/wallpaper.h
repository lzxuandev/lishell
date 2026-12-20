#ifndef COMPONENT_WALLPAPER_H
#define COMPONENT_WALLPAPER_H

#include "core/animation.h"
#include "core/timer.h"
#include "service/wallpaper.h"

#include "style.h"

struct wallpaper_panel
{
    struct wallpaper_store store;
    struct timer scroll_timer;
    struct timer caret_timer;
    bool caret_visible;
    bool search_focused;
    double search_right;
    GString *search;
    struct animation motion;
    double position;
    double start;
    double target;
    double press_x;
    double press_position;
    bool active;
    bool touched;
    bool pressed;
    bool dragging;
    bool settled_press;
    bool scrolling;
    void (*changed)(void *data, bool applied);
    void *data;
};

void wallpaper_init(struct wallpaper_panel *panel, struct event *event, void (*changed)(void *, bool), void *data);
void wallpaper_update(struct wallpaper_panel *panel);
void wallpaper_destroy(struct wallpaper_panel *panel);

void wallpaper_set_focus(struct wallpaper_panel *panel, bool focused);
const struct component_style *wallpaper_get_style(void);
bool wallpaper_get_carousel_hit(double height, double y);
bool wallpaper_get_focus(const struct wallpaper_panel *panel);
bool wallpaper_get_search_hit(const struct wallpaper_panel *panel, double x, double y);
void wallpaper_set_search(struct wallpaper_panel *panel, const char *text);
const char *wallpaper_get_search(const struct wallpaper_panel *panel);
void wallpaper_key(struct wallpaper_panel *panel, uint32_t sym, const char *text);
void wallpaper_open(struct wallpaper_panel *panel);
void wallpaper_close(struct wallpaper_panel *panel);
void wallpaper_move(struct wallpaper_panel *panel, int step);
void wallpaper_scroll(struct wallpaper_panel *panel, double delta, bool discrete);
void wallpaper_press(struct wallpaper_panel *panel, double x);
void wallpaper_drag(struct wallpaper_panel *panel, double x);
void wallpaper_release(struct wallpaper_panel *panel, int index);
void wallpaper_apply(struct wallpaper_panel *panel);
int wallpaper_hit(const struct wallpaper_panel *panel, double width, double height, double x, double y);
void wallpaper_draw(struct wallpaper_panel *panel, cairo_t *cr, double width, double height);

#endif
