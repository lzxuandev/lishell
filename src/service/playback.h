#ifndef PLAYBACK_H
#define PLAYBACK_H

#include <cairo.h>
#include <glib.h>
#include "core/timer.h"
#include "music.h"

enum playback_action
{
    PLAYBACK_CONNECT,
    PLAYBACK_REFRESH,
    PLAYBACK_PREVIOUS,
    PLAYBACK_TOGGLE,
    PLAYBACK_NEXT,
    PLAYBACK_LIBRARY,
    PLAYBACK_SELECT,
    PLAYBACK_RANDOM,
};

struct playback_song
{
    char *uri;
    char *title;
    char *search_title;
};

struct playback
{
    struct event *event;
    struct event_subscriber idle;
    struct event_subscriber completion;
    struct timer reconnect_timer;
    GThreadPool *worker;
    GAsyncQueue *results;
    unsigned pending;
    bool ready;
    bool loading;
    struct music_info info;
    cairo_surface_t *cover;
    GPtrArray *songs;
    void (*on_changed)(void *data, bool track_changed);
    void *data;
};

void playback_init(struct playback *player, struct event *event, void (*changed)(void *, bool), void *data);
void playback_update(struct playback *player);
void playback_destroy(struct playback *player);
void playback_request(struct playback *player, enum playback_action action, const char *uri);

#endif
