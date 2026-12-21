#ifndef ISLAND_H
#define ISLAND_H

#include "component/capture.h"
#include "component/home.h"
#include "component/control.h"
#include "component/launcher.h"
#include "component/music.h"
#include "component/notification.h"
#include "component/power.h"
#include "component/wallpaper.h"
#include "component/volume.h"
#include "service/notifications.h"
#include "service/special_workspace.h"
#include "timer.h"

struct input;
struct surface;
struct workspaces;

enum island_view
{
    VIEW_CLOCK,
    VIEW_WORKSPACE,
    VIEW_SONG,
    VIEW_HOME,
    VIEW_CONTROL,
    VIEW_LAUNCHER,
    VIEW_POWER,
    VIEW_CAPTURE,
    VIEW_RECORDING,
    VIEW_CAPTURE_NOTICE,
    VIEW_MUSIC,
    VIEW_WALLPAPER,
    VIEW_NOTIFICATION,
    VIEW_COUNT,
};

struct island
{
    struct surface *surface;
    struct input *input;
    struct clock_component *clock;
    struct workspaces *workspaces;
    struct special_workspace special;
    struct playback player;
    struct home home;
    struct control_panel control;
    struct capture_panel capture;
    struct launcher_panel launcher;
    struct power_panel power;
    struct music_panel music;
    struct wallpaper_panel wallpaper;
    struct volume_component volume;
    struct notification_component notification;
    struct notifications notifications;
    struct timer notice_timer;
    struct timer music_close_timer;
    bool received_workspace;
    bool wait_for_leave;
    double pointer_x;
    double pointer_y;
    enum island_view view;
    const struct component_style *styles[VIEW_COUNT];
    struct animation transition;
    double start[VIEW_COUNT];
    double opacity[VIEW_COUNT];
};

void island_init(struct island *self, struct event *event, struct surface *surface, struct input *input,
                 struct clock_component *clock, struct workspaces *workspaces, struct devices *devices);
void island_update(struct island *self, uint32_t time);
void island_destroy(struct island *self);

void island_toggle(struct island *self, enum island_view view);
void island_set_view(struct island *self, enum island_view view);
enum island_view island_get_view(const struct island *self);

#endif
