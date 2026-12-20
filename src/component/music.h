#ifndef COMPONENT_MUSIC_H
#define COMPONENT_MUSIC_H

#include "style.h"
#include "core/animation.h"
#include "service/audio.h"
#include "service/playback.h"

enum music_hit
{
    MUSIC_NONE,
    MUSIC_BACK,
    MUSIC_PREVIOUS,
    MUSIC_TOGGLE,
    MUSIC_NEXT,
    MUSIC_LIBRARY,
    MUSIC_SEARCH,
    MUSIC_ROW,
};

struct library
{
    GPtrArray *songs;
    GArray *matches;
    char query[256];
    bool focused;
    bool caret_visible;
    double first; /* Scroll offset in rows; half a row centers the selection. */
    int selected; /* One-based result index, zero for no keyboard selection. */
    int hovered_row;
};

struct music_panel
{
    struct playback *player;
    struct component_style style;
    struct component_style notice_style;
    struct timer caret_timer;
    struct timer spectrum_timer;
    float spectrum[AUDIO_SPECTRUM_BANDS];
    void (*redraw)(void *);
    void *data;
    struct animation motion;
    double start_height;
    bool library;
    bool shortcut;
    unsigned library_version;
    struct library list;
};

void music_panel_init(struct music_panel *panel, struct playback *player, void (*redraw)(void *), void *data);
void music_panel_update(struct music_panel *panel, uint32_t time);
void music_panel_destroy(struct music_panel *panel);

const struct component_style *music_panel_get_style(const struct music_panel *panel);
const struct component_style *music_panel_get_notice_style(const struct music_panel *panel);
void music_panel_draw_notice(const struct music_panel *panel, cairo_t *cr, double width, double height);
void music_panel_open(struct music_panel *panel, bool shortcut);
void music_panel_close(struct music_panel *panel);
void music_panel_sync(struct music_panel *panel);
enum music_hit music_panel_hit(const struct music_panel *panel, double width, double x, double y);
/* Activation and keyboard handlers return true to dismiss the panel. */
bool music_panel_activate(struct music_panel *panel, enum music_hit hit, double y);
bool music_panel_hover(struct music_panel *panel, double width, double x, double y);
bool music_panel_scroll(struct music_panel *panel, double delta);
bool music_panel_key(struct music_panel *panel, uint32_t sym, const char *text);
void music_panel_draw(const struct music_panel *panel, cairo_t *cr, double width, double height);

#endif
