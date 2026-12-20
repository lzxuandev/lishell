#ifndef COMPONENT_CONTROL_H
#define COMPONENT_CONTROL_H

#include "style.h"
#include "core/animation.h"
#include "service/devices.h"
#include "service/monitor.h"

enum control_section
{
    CONTROL_SYSTEM,
    CONTROL_WIFI,
    CONTROL_BLUETOOTH
};
enum control_result
{
    CONTROL_IGNORED,
    CONTROL_HANDLED,
    CONTROL_BACK
};
enum control_pointer_event
{
    POINTER_MOTION,
    POINTER_PRESS,
    POINTER_RELEASE,
    POINTER_SCROLL
};

typedef struct
{
    double x, y, width, height;
} PanelRect;

struct control_hit
{
    PanelRect row, forget;
    char path[SYSTEM_PATH_SIZE];
};

struct control_value
{
    struct animation motion;
    double from, value, target;
};

typedef struct control_panel
{
    struct devices *services;
    struct device_listener listener;
    struct monitor monitor;
    struct component_style style;
    struct control_value drive, switches[2], cards[2];
    struct animation transition;
    enum control_section section, previous_section;
    bool visible, wifi_scan_ready;
    int input_kind;
    uint64_t input_serial, drawn_auth;
    char time[128], date[128], input[65], forget[SYSTEM_PATH_SIZE];
    size_t caret;
    double scroll[2], max_scroll;
    int hover;
    bool reveal_input, volume_dragging;
    int volume_preview;
    PanelRect clock, card[2], toggle[2], handle, viewport, editor, submit, cancel, volume_track;
    struct control_hit hits[8];
    unsigned hit_count;
    void (*changed)(void *);
    void *data;
} ControlPanel;

void control_init(ControlPanel *panel, struct devices *services, void (*changed)(void *), void *data);
void control_update(ControlPanel *panel, uint32_t time);
void control_destroy(ControlPanel *panel);
const struct component_style *control_get_style(const ControlPanel *panel);
void control_set_visible(ControlPanel *panel, bool visible);
bool control_animating(const ControlPanel *panel);
bool control_hit(const ControlPanel *panel, double x, double y);
void control_sync(ControlPanel *panel);
void control_draw(ControlPanel *panel, cairo_t *cr, double width, double height);
enum control_result control_pointer(ControlPanel *panel, enum control_pointer_event event, double x, double y,
                                    double scroll, bool discrete);
enum control_result control_key(ControlPanel *panel, uint32_t key, const char *text, bool ctrl);

#endif
