#include "wallpaper.h"
#include "core/draw.h"

#include <math.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static const struct component_style style = {
    .width = 1000,
    .height = 246,
    .radius = 24,
    .background = {0, 0, 0},
};

enum
{
    wallpaper_header = 26,
    wallpaper_card_width = 176,
    wallpaper_card_height = 110,
    wallpaper_card_radius = 8,
    wallpaper_stride = wallpaper_card_width + 16,
    carousel_padding = 34,
};

static uint32_t now_ms(void)
{
    return (uint32_t)(g_get_monotonic_time() / 1000);
}

static int wallpaper_index(const struct wallpaper_panel *panel, double slot)
{
    int count = wallpaper_count(&panel->store);
    if (!count) return -1;
    int index = (int)fmod(round(slot), count);
    return index < 0 ? index + count : index;
}

static void set_position(struct wallpaper_panel *panel, double position)
{
    panel->position = position;
    int center = wallpaper_index(panel, position);
    if (center != panel->store.center) wallpaper_prepare(&panel->store, center);
}

static void sample(struct wallpaper_panel *panel, uint32_t now)
{
    if (!panel->motion.running) return;
    animation_update(&panel->motion, now);
    set_position(panel, animation_lerp(&panel->motion, panel->start, panel->target));
}

void wallpaper_update(struct wallpaper_panel *panel)
{
    if (!panel->motion.running) return;
    sample(panel, now_ms());
    // Keep both endpoints unwrapped when retargeting across the last/first seam.
    if (!panel->motion.running) {
        panel->target = wallpaper_index(panel, panel->target);
        set_position(panel, panel->target);
    }
}

static void snap(struct wallpaper_panel *panel, double target)
{
    uint32_t now = now_ms();
    sample(panel, now);
    panel->start = panel->position;
    panel->target = round(target);
    if (panel->start != panel->target) {
        animation_init(&panel->motion, 350);
        animation_update(&panel->motion, now);
    } else {
        panel->motion.running = false;
        panel->target = wallpaper_index(panel, target);
        set_position(panel, panel->target);
    }
    panel->changed(panel->data, false);
}

static void cancel_scroll(struct wallpaper_panel *panel)
{
    if (!panel->scrolling) return;
    timer_stop(&panel->scroll_timer);
    panel->scrolling = false;
}

static void on_scroll_end(uint64_t, void *data)
{
    struct wallpaper_panel *panel = data;
    if (panel->scrolling && panel->active) {
        panel->scrolling = false;
        snap(panel, panel->position);
    }
}

static void on_blink(uint64_t expirations, void *data)
{
    struct wallpaper_panel *panel = data;
    if (expirations % 2) panel->caret_visible = !panel->caret_visible;
    panel->changed(panel->data, false);
}

static void reset_caret(struct wallpaper_panel *panel)
{
    panel->caret_visible = true;
    timer_start(&panel->caret_timer, 500, 500);
}

static void choose_current(struct wallpaper_panel *panel)
{
    int current = wallpaper_current(&panel->store);
    panel->target = current < 0 ? 0 : current;
    set_position(panel, panel->target);
}

static void on_store(void *data, enum wallpaper_change change)
{
    struct wallpaper_panel *panel = data;
    if (!panel->active) return;
    if (change == WALLPAPER_CURRENT && !panel->touched && !panel->pressed) choose_current(panel);
    if (change == WALLPAPER_SCANNED) {
        if (!wallpaper_count(&panel->store)) {
            cancel_scroll(panel);
            panel->pressed = false;
            panel->dragging = false;
            panel->motion.running = false;
            panel->touched = false;
        }
        if (panel->touched || panel->pressed)
            set_position(panel, panel->position);
        else
            choose_current(panel);
    }
    panel->changed(panel->data, change == WALLPAPER_APPLIED);
}

void wallpaper_init(struct wallpaper_panel *panel, struct event *event, void (*changed)(void *, bool), void *data)
{
    *panel = (struct wallpaper_panel){.changed = changed, .data = data, .search = g_string_new(NULL)};
    wallpaper_store_init(&panel->store, event, on_store, panel);
    timer_init(&panel->scroll_timer, event, on_scroll_end, panel);
    timer_init(&panel->caret_timer, event, on_blink, panel);
}

void wallpaper_open(struct wallpaper_panel *panel)
{
    panel->active = true;
    panel->search_right = 0;
    g_string_truncate(panel->search, 0);
    wallpaper_store_set_query(&panel->store, "");
    panel->touched = false;
    choose_current(panel);
    wallpaper_store_update(&panel->store);
}

void wallpaper_close(struct wallpaper_panel *panel)
{
    panel->active = false;
    wallpaper_set_focus(panel, false);
    cancel_scroll(panel);
    panel->motion.running = false;
    panel->pressed = false;
    panel->dragging = false;
    wallpaper_prepare(&panel->store, -1);
}

void wallpaper_destroy(struct wallpaper_panel *panel)
{
    timer_destroy(&panel->caret_timer);
    timer_destroy(&panel->scroll_timer);
    g_string_free(panel->search, TRUE);
    wallpaper_store_destroy(&panel->store);
    *panel = (struct wallpaper_panel){0};
}

void wallpaper_set_focus(struct wallpaper_panel *panel, bool focused)
{
    panel->search_focused = focused;
    if (focused) {
        reset_caret(panel);
    } else {
        timer_stop(&panel->caret_timer);
        panel->caret_visible = false;
    }
}

bool wallpaper_get_focus(const struct wallpaper_panel *panel)
{
    return panel->search_focused;
}

void wallpaper_set_search(struct wallpaper_panel *panel, const char *text)
{
    cancel_scroll(panel);
    animation_destroy(&panel->motion);
    panel->pressed = panel->dragging = false;
    panel->touched = false;
    g_string_assign(panel->search, text);
    if (panel->search_focused) reset_caret(panel);
    wallpaper_store_set_query(&panel->store, panel->search->str);
    choose_current(panel);
    panel->changed(panel->data, false);
}

const char *wallpaper_get_search(const struct wallpaper_panel *panel)
{
    return panel->search->str;
}

void wallpaper_key(struct wallpaper_panel *panel, uint32_t sym, const char *text)
{
    if (panel->store.apply.thread) return;
    if (sym == XKB_KEY_slash || sym == XKB_KEY_Escape) {
        wallpaper_set_focus(panel, sym == XKB_KEY_slash && !panel->search_focused);
        panel->changed(panel->data, false);
        return;
    }
    if (!panel->search_focused) {
        if (sym == XKB_KEY_h) sym = XKB_KEY_Left;
        if (sym == XKB_KEY_l) sym = XKB_KEY_Right;
    }
    const char *query = wallpaper_get_search(panel);
    switch (sym) {
    case XKB_KEY_Left:
        wallpaper_move(panel, -1);
        break;
    case XKB_KEY_Right:
        wallpaper_move(panel, 1);
        break;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        wallpaper_apply(panel);
        break;
    case XKB_KEY_BackSpace:
        if (panel->search_focused && *query) {
            const char *last = g_utf8_prev_char(query + panel->search->len);
            char *shorter = g_strndup(query, last - query);
            wallpaper_set_search(panel, shorter);
            g_free(shorter);
        }
        break;
    default:
        if (panel->search_focused && *text && g_unichar_isprint(g_utf8_get_char(text)) && panel->search->len < 256) {
            char *next = g_strconcat(query, text, NULL);
            wallpaper_set_search(panel, next);
            g_free(next);
        }
    }
}

void wallpaper_move(struct wallpaper_panel *panel, int step)
{
    if (!step || panel->pressed || panel->store.apply.thread || wallpaper_count(&panel->store) < 2) return;
    panel->touched = true;
    cancel_scroll(panel);
    // Accumulate wheel detents against the destination, not the half-drawn position.
    snap(panel, round(panel->target) + step);
}

void wallpaper_scroll(struct wallpaper_panel *panel, double delta, bool discrete)
{
    if (discrete) {
        wallpaper_move(panel, (int)delta);
        return;
    }
    int count = wallpaper_count(&panel->store);
    if (count < 2 || panel->pressed || panel->store.apply.thread) return;
    panel->touched = true;
    wallpaper_update(panel);
    panel->motion.running = false;
    panel->target = fmod(panel->position + delta / 55.0, count);
    set_position(panel, panel->target);
    timer_start(&panel->scroll_timer, 105, 0);
    panel->scrolling = true;
    panel->changed(panel->data, false);
}

void wallpaper_press(struct wallpaper_panel *panel, double x)
{
    if (panel->store.apply.thread || !wallpaper_count(&panel->store)) return;
    panel->settled_press = !panel->motion.running && !panel->scrolling;
    cancel_scroll(panel);
    wallpaper_update(panel);
    panel->motion.running = false;
    panel->pressed = true;
    panel->dragging = false;
    panel->press_x = x;
    panel->press_position = panel->position;
}

void wallpaper_drag(struct wallpaper_panel *panel, double x)
{
    if (!panel->pressed || wallpaper_count(&panel->store) < 2) return;
    double distance = x - panel->press_x;
    if (!panel->dragging && fabs(distance) < 5) return;
    panel->dragging = true;
    panel->touched = true;
    set_position(panel, panel->press_position - distance / wallpaper_stride);
    panel->changed(panel->data, false);
}

void wallpaper_release(struct wallpaper_panel *panel, int index)
{
    if (!panel->pressed) return;
    panel->pressed = false;
    double target = panel->position;
    if (!panel->dragging && index >= 0) {
        panel->touched = true;
        if (panel->settled_press && index == wallpaper_index(panel, target)) {
            wallpaper_apply(panel);
            return;
        }
        int count = wallpaper_count(&panel->store);
        double offset = remainder(index - target, count);
        if (offset <= -count * 0.5) offset += count;
        target += offset;
    }
    panel->dragging = false;
    snap(panel, target);
}

void wallpaper_apply(struct wallpaper_panel *panel)
{
    if (panel->pressed || panel->motion.running || panel->scrolling || panel->store.apply.thread) return;
    int index = wallpaper_index(panel, panel->position);
    if (index < 0) return;
    panel->touched = true;
    wallpaper_store_apply(&panel->store, index);
    panel->changed(panel->data, false);
}

const struct component_style *wallpaper_get_style(void)
{
    return &style;
}

bool wallpaper_get_carousel_hit(double height, double y)
{
    return y >= wallpaper_header + carousel_padding && y < height - carousel_padding;
}

struct card
{
    int index;
    double x;
    double y;
    double width;
    double height;
    double brightness;
};

static double interpolate(double from, double to, double progress)
{
    return from + (to - from) * progress;
}

// Both painting and hit testing use the same fractional carousel geometry.
static int layout_cards(const struct wallpaper_panel *panel, double width, double height, struct card cards[7])
{
    int count = wallpaper_count(&panel->store);
    if (!count || height < 2 * carousel_padding + 10 || width < 64) return 0;
    double fit = fmin(1, (height - 2 * carousel_padding) / (wallpaper_card_height * 1.1));
    double center = round(panel->position);
    int used = 0;
    for (int i = 0; i < 7; i++) {
        int offset = (i % 2 ? 1 : -1) * (3 - i / 2);
        double slot = center + offset;
        double relative = slot - panel->position;
        double distance = fabs(relative);
        if (relative <= -count * 0.5 || relative > count * 0.5 || distance >= 2.75) continue;

        static const double scales[] = {1.10, 0.94, 0.82, 0.745};
        static const double brightness[] = {1, 0.55, 0.3575, 0};
        int band = (int)distance;
        double progress = (distance - band) / (band == 2 ? 0.75 : 1);
        double scale = fit * interpolate(scales[band], scales[band + 1], progress);
        double w = wallpaper_card_width * scale;
        double h = wallpaper_card_height * scale;
        double x = width / 2 + relative * wallpaper_stride - w / 2;
        if (x + w <= 12 || x >= width - 12) continue;
        cards[used++] = (struct card){
            .index = wallpaper_index(panel, slot),
            .x = x,
            .y = (height - h) / 2,
            .width = w,
            .height = h,
            .brightness = interpolate(brightness[band], brightness[band + 1], progress),
        };
    }
    return used;
}

int wallpaper_hit(const struct wallpaper_panel *panel, double width, double height, double x, double y)
{
    if (!panel->active || panel->store.apply.thread || x < 12 || x >= width - 12) return -1;
    if (!wallpaper_get_carousel_hit(height, y)) return -1;
    height -= wallpaper_header;
    y -= wallpaper_header;
    struct card cards[7];
    int count = layout_cards(panel, width, height, cards);
    for (int i = count - 1; i >= 0; i--) {
        const struct card *card = &cards[i];
        if (x >= card->x && x < card->x + card->width && y >= card->y && y < card->y + card->height) {
            return card->index;
        }
    }
    return -1;
}

static void draw_card(cairo_t *cr, const struct card *card, const struct wallpaper_preview *preview, bool current)
{
    cairo_save(cr);
    draw_rounded_rect(cr, card->x, card->y, card->width, card->height, wallpaper_card_radius);
    cairo_clip(cr);
    bool invalid = preview && !preview->image;
    cairo_set_source_rgba(cr, 0.867, 0.867, 0.867, (invalid ? 0.07 : 0.14) * card->brightness);
    cairo_paint(cr);
    if (preview && preview->image) {
        int width = cairo_image_surface_get_width(preview->image);
        int height = cairo_image_surface_get_height(preview->image);
        double scale = fmax(card->width / width, card->height / height);
        cairo_save(cr);
        cairo_translate(cr, card->x + (card->width - width * scale) / 2, card->y + (card->height - height * scale) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, preview->image, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint_with_alpha(cr, card->brightness);
        cairo_restore(cr);
    }
    if (current) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_arc(cr, card->x + card->width - 9, card->y + 9, 2.6, 0, 2 * M_PI);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

bool wallpaper_get_search_hit(const struct wallpaper_panel *panel, double x, double y)
{
    return x >= 40 && x < panel->search_right && y >= 12 && y < 40;
}

static void draw_search(struct wallpaper_panel *panel, cairo_t *cr, double width)
{
    const char *query = wallpaper_get_search(panel);
    cairo_set_source_rgb(cr, 0.46, 0.46, 0.46);
    cairo_set_line_width(cr, 1.4);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(cr);
    cairo_arc(cr, 25, 25, 4.5, 0, 2 * M_PI);
    cairo_move_to(cr, 28.2, 28.2);
    cairo_line_to(cr, 31.5, 31.5);
    cairo_stroke(cr);
    draw_label(cr, "awww", "Inter Medium 11px", width - 80, 12, 60, 28, PANGO_ALIGN_RIGHT);
    PangoLayout *line = draw_text_layout(cr, *query ? query : "Search wallpapers", "Inter Medium 12px");
    int w, h;
    pango_layout_get_pixel_size(line, &w, &h);
    double x = *query ? fmin(43, width - 90 - w) : 43;
    panel->search_right = fmin(width - 84, x + w + 6);
    cairo_save(cr);
    cairo_rectangle(cr, 40, 12, width - 124, 28);
    cairo_clip(cr);
    if (*query) cairo_set_source_rgb(cr, 0.75, 0.75, 0.75);
    cairo_move_to(cr, x, 26 - h / 2.0);
    pango_cairo_show_layout(cr, line);
    if (panel->caret_visible) {
        cairo_set_source_rgb(cr, 0.7, 0.77, 0.85);
        cairo_rectangle(cr, *query ? x + w + 1 : 41, 19, 1, 14);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    g_object_unref(line);

    cairo_pattern_t *fade = cairo_pattern_create_linear(18, 0, width - 18, 0);
    cairo_pattern_add_color_stop_rgba(fade, 0, 1, 1, 1, 0);
    cairo_pattern_add_color_stop_rgba(fade, 0.5, 1, 1, 1, 0.065);
    cairo_pattern_add_color_stop_rgba(fade, 1, 1, 1, 1, 0);
    cairo_set_source(cr, fade);
    cairo_pattern_destroy(fade);
    cairo_rectangle(cr, 18, 48, width - 36, 1);
    cairo_fill(cr);
}

static void draw_carousel(const struct wallpaper_panel *panel, cairo_t *cr, double width, double height)
{
    const struct wallpaper_store *store = &panel->store;
    const char *status = store->error;
    int selected = wallpaper_index(panel, panel->position);
    if (selected < 0) {
        if (!status)
            status = store->scan.thread ? "Loading…" : (*wallpaper_get_search(panel) ? "No matches" : "No wallpapers");
        cairo_set_source_rgb(cr, 0.477, 0.477, 0.477);
        draw_label(cr, status, "Inter Bold 12px", 12, 0, width - 24, height, PANGO_ALIGN_CENTER);
        return;
    }
    double inner = width - 24;
    char counter[32];
    g_snprintf(counter, sizeof(counter), "%d/%d", selected + 1, wallpaper_count(store));
    char *name = g_filename_display_basename(wallpaper_path(store, selected));
    char *extension = strrchr(name, '.');
    if (extension && extension != name) *extension = '\0';
    cairo_set_source_rgb(cr, 0.45, 0.45, 0.45);
    draw_label(cr, name, "Inter Bold 9px", 12, height - 30, inner * 0.7, 18, PANGO_ALIGN_LEFT);
    g_free(name);
    cairo_set_source_rgb(cr, 0.52, 0.52, 0.52);
    draw_label(cr, counter, "Inter Bold 9px", 12 + inner * 0.75, height - 30, inner * 0.25, 18, PANGO_ALIGN_RIGHT);
    if (status) draw_label(cr, status, "Inter Medium 11px", width / 2, 26, inner / 2, 18, PANGO_ALIGN_RIGHT);

    struct card cards[7];
    int count = layout_cards(panel, width, height, cards);
    cairo_save(cr);
    cairo_rectangle(cr, 12, carousel_padding, inner, height - 2 * carousel_padding);
    cairo_clip(cr);
    for (int i = 0; i < count; i++) {
        const struct card *card = &cards[i];
        bool current = store->current && !strcmp(store->current, wallpaper_path(store, card->index));
        draw_card(cr, card, wallpaper_preview(store, card->index), current);
    }
    cairo_restore(cr);
}

void wallpaper_draw(struct wallpaper_panel *panel, cairo_t *cr, double width, double height)
{
    if (width < 160 || height < wallpaper_header + 62) return;
    cairo_save(cr);
    draw_search(panel, cr, width);
    cairo_translate(cr, 0, wallpaper_header);
    draw_carousel(panel, cr, width, height - wallpaper_header);
    cairo_restore(cr);
}
