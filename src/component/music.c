#include "music.h"
#include "clock.h"
#include "core/draw.h"

#include <math.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static const double highlight = 0xdd / 255.0;

static const struct component_style style = {
    .width = 400,
    .height = 90,
    .max_height = 400,
    .radius = 20,
    .background = {0, 0, 0},
};

enum
{
    notice_width = 260,
    notice_padding = 26,
    search_left = 36,
    search_top = 102,
    search_height = 36,
    list_top = 146,
    row_height = 30,
    visible_rows = 8
};

static int total(const struct library *list)
{
    return list->songs ? (int)list->songs->len : 0;
}

static int results(const struct library *list)
{
    return list->matches ? (int)list->matches->len : total(list);
}

static const struct playback_song *song_at(const struct library *list, int index)
{
    if (index < 0 || index >= results(list)) return NULL;
    if (list->matches) index = g_array_index(list->matches, int, index);
    return g_ptr_array_index(list->songs, index);
}

static void filter_songs(struct library *list)
{
    list->first = 0;
    list->selected = 0;
    list->hovered_row = 0;
    g_clear_pointer(&list->matches, g_array_unref);
    if (!list->query[0]) return;

    char *needle = g_utf8_casefold(list->query, -1);
    list->matches = g_array_new(false, false, sizeof(int));
    for (int i = 0; i < total(list); i++) {
        const struct playback_song *song = g_ptr_array_index(list->songs, i);
        if (strstr(song->search_title, needle)) g_array_append_val(list->matches, i);
    }
    g_free(needle);
}

static void select_index(struct library *list, int index)
{
    int count = results(list);
    if (!count) return;
    index = CLAMP(index, 0, count - 1);
    list->selected = index + 1;
    list->first = CLAMP(index - (visible_rows - 1) / 2.0, 0, MAX(0, count - visible_rows));
    list->hovered_row = 0;
}

static void library_set_songs(struct library *list, const struct playback *player)
{
    if (list->songs == player->songs) return;
    // A refresh may finish after the user has already moved off the current song.
    GPtrArray *previous = list->songs;
    const struct playback_song *selected = song_at(list, list->selected - 1);
    const char *uri = selected ? selected->uri : player->info.uri;
    list->songs = player->songs ? g_ptr_array_ref(player->songs) : NULL;
    filter_songs(list);
    if (!list->focused && results(list)) {
        int index = 0;
        for (int i = 0; i < results(list); i++) {
            if (!strcmp(song_at(list, i)->uri, uri)) {
                index = i;
                break;
            }
        }
        select_index(list, index);
    }
    if (previous) g_ptr_array_unref(previous);
}

static void library_reset(struct library *list)
{
    g_clear_pointer(&list->matches, g_array_unref);
    g_clear_pointer(&list->songs, g_ptr_array_unref);
    *list = (struct library){0};
}

static double search_right(const struct library *list, double width)
{
    int digits = 1;
    for (int n = total(list); n >= 10; n /= 10) digits++;
    return width - 14 - 9 - 45 - digits * 9;
}

static bool library_search_hit(const struct library *list, double width, double x, double y)
{
    return x >= search_left && x < search_right(list, width) && y >= search_top && y < search_top + search_height;
}

static int library_row(const struct library *list, double y)
{
    if (y < list_top || y >= list_top + visible_rows * row_height) return 0;
    int index = (int)floor(list->first + (y - list_top) / row_height);
    return index < results(list) ? index + 1 : 0;
}

static bool library_scroll(struct library *list, double delta)
{
    if (delta == 0) return false;
    int last = MAX(0, results(list) - visible_rows);
    double first = CLAMP(list->first + (delta > 0 ? 1 : -1), 0, last);
    if (first == list->first) return false;
    list->first = first;
    list->hovered_row = 0;
    list->selected = 0;
    return true;
}

static bool library_key(struct library *list, uint32_t sym, const char *text)
{
    if (sym == XKB_KEY_Escape || sym == XKB_KEY_Tab || sym == XKB_KEY_slash) {
        list->focused = false;
        if (!list->selected) select_index(list, (int)ceil(list->first));
        return true;
    }

    size_t length = strlen(list->query);
    if (sym == XKB_KEY_BackSpace) {
        if (!length) return false;
        char *last = g_utf8_prev_char(list->query + length);
        *last = '\0';
    } else {
        if (!text[0] || !g_utf8_validate(text, -1, NULL) || strlen(text) >= sizeof(list->query) - length) return false;
        for (const char *p = text; *p; p = g_utf8_next_char(p)) {
            if (g_unichar_iscntrl(g_utf8_get_char(p))) return false;
        }
        strcpy(list->query + length, text);
    }
    filter_songs(list);
    return true;
}

static void draw_search(const struct library *list, cairo_t *cr, double width)
{
    double right = search_right(list, width);
    char count[32];
    g_snprintf(count, sizeof(count), "%d %s", total(list), total(list) == 1 ? "song" : "songs");
    cairo_set_source_rgb(cr, 0.7, 0.7, 0.7);
    draw_label(cr, count, "Inter Bold 13px", right + 9, search_top, width - right - 23, search_height,
               PANGO_ALIGN_RIGHT);
    cairo_new_path(cr);
    cairo_set_line_width(cr, 1.3);
    cairo_set_source_rgb(cr, 0.43, 0.43, 0.43);
    cairo_arc(cr, 20, 119, 4.5, 0, 2 * M_PI);
    cairo_move_to(cr, 23, 122);
    cairo_line_to(cr, 27, 126);
    cairo_stroke(cr);

    cairo_set_line_width(cr, 1);
    cairo_set_source_rgb(cr, 0.17, 0.17, 0.17);
    draw_rounded_rect(cr, search_left, search_top, right - search_left, search_height, (int)(search_height / 2));
    cairo_stroke(cr);
    double left = search_left + 13;
    double available = right - left - 13;
    if (!list->focused) {
        cairo_set_source_rgba(cr, 0.867, 0.867, 0.867, list->query[0] ? 1 : 0.55);
        draw_label(cr, list->query[0] ? list->query : "Search music...", "Inter Bold 13px", left, search_top, available, search_height, PANGO_ALIGN_LEFT);
        return;
    }
    PangoLayout *line = draw_text_layout(cr, list->query, "Inter Bold 13px");
    int w, h;
    pango_layout_get_pixel_size(line, &w, &h);
    double x = left + fmin(0, available - w - 2);
    double center = search_top + search_height / 2.0;
    cairo_save(cr);
    cairo_rectangle(cr, left, search_top, available, search_height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    cairo_move_to(cr, x, center - h / 2.0);
    pango_cairo_show_layout(cr, line);
    if (list->caret_visible) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, x + w + 1, center - 7, 1, 14);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    g_object_unref(line);
}

static void draw_spectrum(cairo_t *cr, const float *levels, double x, double y,
                          double spacing, double bar_width, double max_height)
{
    double center = (AUDIO_SPECTRUM_BANDS - 1) / 2.0;
    double left = x - center * spacing - bar_width / 2;
    for (int i = 0; i < AUDIO_SPECTRUM_BANDS; i++) {
        double weight = 1 - fabs(i - center) / center;
        double min_bar = 2 + 0.18 * (max_height - 2) * weight;
        double max_bar = 2 + (max_height - 2) * (0.6 + 0.4 * weight);
        double height = min_bar + (max_bar - min_bar) * levels[i];
        draw_rounded_rect(cr, left + i * spacing, y - height / 2, bar_width, height, bar_width / 2);
    }
    cairo_fill(cr);
}

static void draw_row(const struct music_panel *panel, cairo_t *cr, int index, double width)
{
    const struct library *list = &panel->list;
    const struct playback *player = panel->player;
    const struct playback_song *song = song_at(list, index);
    double top = list_top + (index - list->first) * row_height;
    if (!strcmp(song->uri, player->info.uri)) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
        draw_rounded_rect(cr, 14, top + 1, width, row_height - 2, 7);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, highlight, highlight, highlight);
        if (player->info.state == MUSIC_PLAYING) {
            draw_spectrum(cr, panel->spectrum, 31, top + row_height / 2.0, 3, 1.5, 12);
        } else {
            cairo_rectangle(cr, 27, top + 10, 2.5, 10);
            cairo_rectangle(cr, 32, top + 10, 2.5, 10);
            cairo_fill(cr);
        }
    } else {
        char number[16];
        g_snprintf(number, sizeof(number), "%02d", index + 1);
        cairo_set_source_rgb(cr, 0.43, 0.43, 0.43);
        draw_label(cr, number, "Inter Bold 11px", 24, top, 29, row_height, PANGO_ALIGN_LEFT);
    }
    double gray = list->hovered_row == index + 1 || list->selected == index + 1 ? highlight : 0.533;
    cairo_set_source_rgb(cr, gray, gray, gray);
    draw_label(cr, song->title, "Inter Bold 13px", 54, top, width - 48, row_height, PANGO_ALIGN_LEFT);
}

static void library_draw(const struct music_panel *panel, cairo_t *cr, double width, double height)
{
    const struct library *list = &panel->list;
    const struct playback *player = panel->player;
    cairo_set_source_rgb(cr, 0.14, 0.14, 0.14);
    cairo_rectangle(cr, 14, 90, width - 28, 1);
    cairo_fill(cr);
    draw_search(list, cr, width);
    double visible = height - list_top - 14;
    if (visible <= 0) return;
    int count = results(list);
    if (!player->ready || player->loading || !count) {
        const char *message = list->query[0] ? "No matching songs" : "No songs";
        if (!player->ready)
            message = "MPD unavailable";
        else if (player->loading)
            message = "Loading…";
        cairo_set_source_rgb(cr, 0.533, 0.533, 0.533);
        draw_label(cr, message, "Inter Bold 13px", 14, list_top, width - 28, MIN(48, visible), PANGO_ALIGN_CENTER);
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, 14, list_top, width - 28, visible);
    cairo_clip(cr);
    double row_width = width - 28;
    if (count > visible_rows) {
        row_width -= 9;
        double thumb = MIN(visible, MAX(12, visible * visible_rows / count));
        double y = list_top + (visible - thumb) * list->first / (count - visible_rows);
        cairo_set_source_rgb(cr, 0.3, 0.3, 0.3);
        draw_rounded_rect(cr, width - 19, y, 4, thumb, 2);
        cairo_fill(cr);
    }
    for (int index = (int)floor(list->first); index < count && index < list->first + visible_rows; index++) {
        draw_row(panel, cr, index, row_width);
    }
    cairo_restore(cr);
}

enum
{
    button_width = 30
};

static double controls_left(double width)
{
    return width - 14 - button_width * 4;
}

static bool button_enabled(const struct playback *player, enum music_hit hit)
{
    if (hit == MUSIC_LIBRARY) return true;
    if (!player->ready) return false;
    if (hit == MUSIC_NEXT) return player->info.can_next;
    if (hit == MUSIC_PREVIOUS) return player->info.state != MUSIC_STOPPED;
    return hit == MUSIC_TOGGLE;
}

static void on_blink(uint64_t expirations, void *data)
{
    struct music_panel *panel = data;
    if (expirations % 2) panel->list.caret_visible = !panel->list.caret_visible;
    panel->redraw(panel->data);
}

static void on_spectrum_tick(uint64_t expirations, void *data)
{
    (void)expirations;
    struct music_panel *panel = data;
    float levels[AUDIO_SPECTRUM_BANDS];
    audio_spectrum_read(levels);
    bool changed = false;
    for (int i = 0; i < AUDIO_SPECTRUM_BANDS; i++) {
        float level = fmaxf(levels[i], panel->spectrum[i] - 0.12f);
        if (level != panel->spectrum[i]) changed = true;
        panel->spectrum[i] = level;
    }
    if (changed) panel->redraw(panel->data);
}

static void set_focus(struct music_panel *panel, bool focused)
{
    panel->list.focused = focused;
    panel->list.caret_visible = focused;
    if (focused)
        timer_start(&panel->caret_timer, 500, 500);
    else
        timer_stop(&panel->caret_timer);
}

void music_panel_init(struct music_panel *panel, struct playback *player, void (*redraw)(void *), void *data)
{
    *panel = (struct music_panel){.player = player, .style = style, .redraw = redraw, .data = data};
    panel->notice_style = *clock_get_style();
    panel->notice_style.width = notice_width;
    timer_init(&panel->caret_timer, player->event, on_blink, panel);
    timer_init(&panel->spectrum_timer, player->event, on_spectrum_tick, panel);
}

void music_panel_update(struct music_panel *panel, uint32_t time)
{
    if (!animation_get_running(&panel->motion)) return;
    animation_update(&panel->motion, time);
    double target = panel->library ? style.max_height : style.height;
    panel->style.height = animation_lerp(&panel->motion, panel->start_height, target);
}

void music_panel_destroy(struct music_panel *panel)
{
    timer_destroy(&panel->caret_timer);
    timer_destroy(&panel->spectrum_timer);
    audio_spectrum_set_enabled(false);
    library_reset(&panel->list);
    *panel = (struct music_panel){0};
}

const struct component_style *music_panel_get_style(const struct music_panel *panel)
{
    return &panel->style;
}

const struct component_style *music_panel_get_notice_style(const struct music_panel *panel)
{
    return &panel->notice_style;
}

void music_panel_draw_notice(const struct music_panel *panel, cairo_t *cr, double width, double height)
{
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_label(cr, panel->player->info.title, "Inter Bold 15px", notice_padding, 0, width - 2 * notice_padding,
               fmin(height, panel->notice_style.height), PANGO_ALIGN_CENTER);
}

void music_panel_open(struct music_panel *panel, bool shortcut)
{
    library_reset(&panel->list);
    panel->library = false;
    panel->shortcut = shortcut;
    panel->style = style;
    animation_destroy(&panel->motion);
    audio_spectrum_set_enabled(true);
    timer_start(&panel->spectrum_timer, 40, 40);
    playback_request(panel->player, PLAYBACK_CONNECT, NULL);
}

void music_panel_close(struct music_panel *panel)
{
    panel->shortcut = false;
    timer_stop(&panel->spectrum_timer);
    audio_spectrum_set_enabled(false);
    memset(panel->spectrum, 0, sizeof(panel->spectrum));
    set_focus(panel, false);
    panel->list.hovered_row = 0;
    panel->list.selected = 0;
}

void music_panel_sync(struct music_panel *panel)
{
    if (!panel->library) return;
    struct playback *player = panel->player;
    library_set_songs(&panel->list, player);
    if (player->ready && !player->loading &&
        (!player->songs || panel->library_version != player->info.library_version)) {
        panel->library_version = player->info.library_version;
        playback_request(player, PLAYBACK_LIBRARY, NULL);
    }
}

enum music_hit music_panel_hit(const struct music_panel *panel, double width, double x, double y)
{
    if (x < 14 || x >= width - 14) return MUSIC_NONE;
    if (panel->library) {
        if (library_search_hit(&panel->list, width, x, y)) return MUSIC_SEARCH;
        if (panel->player->ready && !panel->player->loading && library_row(&panel->list, y)) return MUSIC_ROW;
    }
    double left = controls_left(width);
    if (x < left) return y >= 21 && y < 69 ? MUSIC_BACK : MUSIC_NONE;
    if (y < 31 || y >= 59) return MUSIC_NONE;
    enum music_hit hit = MUSIC_PREVIOUS + (int)((x - left) / button_width);
    return button_enabled(panel->player, hit) ? hit : MUSIC_NONE;
}

bool music_panel_hover(struct music_panel *panel, double width, double x, double y)
{
    int row = 0;
    if (music_panel_hit(panel, width, x, y) == MUSIC_ROW) {
        row = library_row(&panel->list, y);
    }
    if (row == panel->list.hovered_row) return false;
    panel->list.hovered_row = row;
    return true;
}

static bool select_song(struct playback *player, const char *uri)
{
    if (!uri || player->loading || !player->ready) return false;
    playback_request(player, PLAYBACK_SELECT, uri);
    return true;
}

bool music_panel_activate(struct music_panel *panel, enum music_hit hit, double y)
{
    struct playback *player = panel->player;
    if (hit == MUSIC_PREVIOUS || hit == MUSIC_NEXT) {
        if (!button_enabled(player, hit)) return false;
        playback_request(player, hit == MUSIC_PREVIOUS ? PLAYBACK_PREVIOUS : PLAYBACK_NEXT, NULL);
        return true;
    }
    if (hit == MUSIC_ROW) {
        const struct playback_song *song = song_at(&panel->list, library_row(&panel->list, y) - 1);
        return select_song(player, song ? song->uri : NULL);
    }
    set_focus(panel, hit == MUSIC_SEARCH);
    panel->list.selected = 0;
    switch (hit) {
		case MUSIC_TOGGLE:
			playback_request(player, PLAYBACK_TOGGLE, NULL);
			break;
		case MUSIC_LIBRARY:
			panel->library = !panel->library;
			panel->start_height = panel->style.height;
			animation_init(&panel->motion, 350);
			library_reset(&panel->list);
			if (panel->library) {
				panel->library_version = player->info.library_version;
				library_set_songs(&panel->list, player);
				playback_request(player, PLAYBACK_LIBRARY, NULL);
			}
			break;
		default: break;
	}
    return false;
}

bool music_panel_scroll(struct music_panel *panel, double delta)
{
    return panel->library && !panel->player->loading && library_scroll(&panel->list, delta);
}

bool music_panel_key(struct music_panel *panel, uint32_t sym, const char *text)
{
    struct library *list = &panel->list;
    if (panel->library && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || (!list->focused && sym == XKB_KEY_o))) {
        int index = list->selected ? list->selected - 1 : (int)ceil(list->first);
        const struct playback_song *song = song_at(list, index);
        return select_song(panel->player, song ? song->uri : NULL);
    }
    bool up = sym == XKB_KEY_Up || (!list->focused && sym == XKB_KEY_k);
    bool down = sym == XKB_KEY_Down || (!list->focused && sym == XKB_KEY_j);
    if (panel->library && (up || down)) {
        int index = list->selected ? list->selected - 1 + (down ? 1 : -1) : (int)ceil(list->first);
        select_index(list, index);
        return false;
    }
    if (list->focused) {
        if (library_key(list, sym, text)) set_focus(panel, list->focused);
    } else if (sym == XKB_KEY_Tab) {
        music_panel_activate(panel, MUSIC_LIBRARY, 0);
    } else if (sym == XKB_KEY_slash) {
        if (!panel->library) music_panel_activate(panel, MUSIC_LIBRARY, 0);
        set_focus(panel, true);
    } else if (sym == XKB_KEY_Left || sym == XKB_KEY_h) {
        return music_panel_activate(panel, MUSIC_PREVIOUS, 0);
    } else if (sym == XKB_KEY_Right || sym == XKB_KEY_l) {
        return music_panel_activate(panel, MUSIC_NEXT, 0);
    } else if (sym == XKB_KEY_r && panel->player->ready) {
        playback_request(panel->player, PLAYBACK_RANDOM, NULL);
        return true;
    } else if (sym == XKB_KEY_space) {
        music_panel_activate(panel, MUSIC_TOGGLE, 0);
        return panel->shortcut;
    }
    return false;
}

static void draw_icon(cairo_t *cr, enum music_hit hit, bool playing, const float *spectrum)
{
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (hit == MUSIC_LIBRARY) {
        draw_spectrum(cr, spectrum, 9, 9, 5, 3, 22);
    } else if (hit == MUSIC_TOGGLE && playing) {
        draw_rounded_rect(cr, 5, 4, 3, 10, 1);
        draw_rounded_rect(cr, 10, 4, 3, 10, 1);
        cairo_fill(cr);
    } else {
        if (hit == MUSIC_PREVIOUS) {
            cairo_translate(cr, 18, 0);
            cairo_scale(cr, -1, 1);
        }
        if (hit == MUSIC_TOGGLE) cairo_translate(cr, 1.5, 0);
        cairo_move_to(cr, 5, 4);
        cairo_line_to(cr, 13, 9);
        cairo_line_to(cr, 5, 14);
        cairo_close_path(cr);
        if (hit == MUSIC_TOGGLE) {
            cairo_fill(cr);
        } else {
            cairo_move_to(cr, 15, 4);
            cairo_line_to(cr, 15, 14);
            cairo_stroke(cr);
        }
    }
}

void music_panel_draw(const struct music_panel *panel, cairo_t *cr, double width, double height)
{
    const struct playback *player = panel->player;
    double left = controls_left(width);
    if (left <= 77) return;
    draw_cover(cr, player->cover, 14, 21, 48, 6);
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_label(cr, player->info.title[0] ? player->info.title : "No media", "Inter Bold 15px", 71, 21, left - 77, 48,
               PANGO_ALIGN_LEFT);
    for (int i = 0; i < 4; i++) {
        enum music_hit hit = MUSIC_PREVIOUS + i;
        cairo_save(cr);
        cairo_translate(cr, left + i * button_width + 6, 36);
        double alpha = button_enabled(player, hit) ? 1 : 0.3;
        cairo_set_source_rgba(cr, 0.8, 0.8, 0.8, alpha);
        if (hit == MUSIC_LIBRARY && panel->library) cairo_set_source_rgb(cr, 1, 1, 1);
        draw_icon(cr, hit, player->info.state == MUSIC_PLAYING, panel->spectrum);
        cairo_restore(cr);
    }
    if (panel->library && height > style.height) library_draw(panel, cr, width, height);
}
