#include "lock.h"
#include "clock.h"
#include "backend/input.h"
#include "backend/wayland.h"
#include "core/draw.h"
#include "core/image.h"
#include "service/wallpaper.h"

#include <math.h>
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>

enum
{
    top_margin = 4,
    unlock_ms = 260
};

static void free_image(void *data)
{
    cairo_surface_destroy(data);
}

static void *load_backgrounds(void *)
{
    g_autoptr(GHashTable) paths = wallpaper_query_outputs();
    GHashTable *images = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_image);
    GHashTableIter iter;
    g_hash_table_iter_init(&iter, paths);
    void *name, *path;
    while (g_hash_table_iter_next(&iter, &name, &path)) {
        cairo_surface_t *image = image_load_file(path, 3840);
        if (image) g_hash_table_insert(images, g_strdup(name), image);
    }
    return images;
}

static void backgrounds_ready(void *data, void *result)
{
    struct lock_screen *self = data;
    self->images = result;
    lock_update(self);
}

static void draw_background(struct lock_screen *self, cairo_t *cr, const char *name, int width, int height)
{
    // The lock surface must remain opaque even when awww or the image is unavailable.
    cairo_set_source_rgb(cr, .055, .055, .065);
    cairo_paint(cr);
    if (!self->images) return;
    cairo_surface_t *image = name ? g_hash_table_lookup(self->images, name) : NULL;
    if (!image && g_hash_table_size(self->images) == 1) {
        GHashTableIter iter;
        void *value;
        g_hash_table_iter_init(&iter, self->images);
        g_hash_table_iter_next(&iter, NULL, &value);
        image = value;
    }
    if (!image) return;
    double w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    double scale = fmax(width / w, height / h);
    cairo_save(cr);
    cairo_translate(cr, (width - w * scale) / 2, (height - h * scale) / 2);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, image, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);
}

// Rounded monoline digits on a 60 x 100 grid. The 9 is a rotated 6.
static void digit_path(cairo_t *cr, char digit)
{
    cairo_new_sub_path(cr);
    switch (digit) {
    case '0':
        cairo_move_to(cr, 0, 50);
        cairo_curve_to(cr, 0, 17, 10, 0, 30, 0);
        cairo_curve_to(cr, 50, 0, 60, 17, 60, 50);
        cairo_curve_to(cr, 60, 83, 50, 100, 30, 100);
        cairo_curve_to(cr, 10, 100, 0, 83, 0, 50);
        cairo_close_path(cr);
        break;
    case '1':
        cairo_move_to(cr, 9, 21);
        cairo_curve_to(cr, 19, 14, 27, 2, 33, 2);
        cairo_curve_to(cr, 39, 2, 39, 8, 39, 16);
        cairo_line_to(cr, 39, 99);
        break;
    case '2':
        cairo_move_to(cr, 2, 19);
        cairo_curve_to(cr, 13, -10, 58, -6, 58, 25);
        cairo_curve_to(cr, 58, 55, 4, 68, 4, 90);
        cairo_curve_to(cr, 4, 97, 10, 99, 20, 99);
        cairo_line_to(cr, 60, 99);
        break;
    case '3':
        cairo_move_to(cr, 3, 13);
        cairo_curve_to(cr, 19, -9, 57, -2, 57, 24);
        cairo_curve_to(cr, 57, 39, 45, 48, 26, 48);
        cairo_curve_to(cr, 47, 48, 60, 57, 60, 73);
        cairo_curve_to(cr, 60, 101, 19, 110, 1, 86);
        break;
    case '4':
        cairo_move_to(cr, 47, 99);
        cairo_line_to(cr, 47, 14);
        cairo_curve_to(cr, 47, -3, 38, -3, 29, 11);
        cairo_curve_to(cr, 16, 31, 1, 49, 1, 59);
        cairo_curve_to(cr, 1, 67, 7, 69, 17, 69);
        cairo_line_to(cr, 63, 69);
        break;
    case '5':
        cairo_move_to(cr, 55, 1);
        cairo_line_to(cr, 25, 1);
        cairo_curve_to(cr, 13, 1, 10, 5, 9, 16);
        cairo_line_to(cr, 7, 34);
        cairo_curve_to(cr, 6, 44, 9, 45, 15, 43);
        cairo_curve_to(cr, 36, 35, 60, 43, 60, 69);
        cairo_curve_to(cr, 60, 101, 20, 110, 1, 87);
        break;
    case '6':
    case '9':
        cairo_save(cr);
        if (digit == '9') {
            cairo_translate(cr, 60, 100);
            cairo_scale(cr, -1, -1);
        }
        cairo_move_to(cr, 49, 1);
        cairo_curve_to(cr, 21, 5, 0, 34, 0, 70);
        cairo_arc_negative(cr, 30, 70, 30, M_PI, -M_PI);
        cairo_restore(cr);
        break;
    case '7':
        cairo_move_to(cr, 0, 1);
        cairo_line_to(cr, 41, 1);
        cairo_curve_to(cr, 59, 1, 63, 9, 53, 24);
        cairo_curve_to(cr, 34, 52, 20, 72, 16, 99);
        break;
    case '8':
        cairo_arc(cr, 30, 24, 24, 0, 2 * M_PI);
        cairo_new_sub_path(cr);
        cairo_save(cr);
        cairo_translate(cr, 30, 74);
        cairo_scale(cr, 30, 26);
        cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
        cairo_restore(cr);
        break;
    }
}

static double smooth(double t)
{
    t = CLAMP(t, 0., 1.);
    return t * t * (3 - 2 * t);
}

static void draw_time(cairo_t *cr, const char *text, int width, int height, double progress, double fade)
{
    if (fade >= 1) return;
    double scale = fmin(width * .72 / 432, height * .23 / 123);
    double destination = top_margin + clock_get_style()->height / 2;
    double y = height / 2. + (destination - height / 2.) * smooth(progress / .94);
    scale += (11. / 123 - scale) * smooth(progress / .88);
    cairo_save(cr);
    cairo_set_tolerance(cr, .05);
    cairo_translate(cr, width / 2., y);
    cairo_scale(cr, scale, scale);
    cairo_set_line_width(cr, 23);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr);
    const double centers[] = {-170, -72, 0, 72, 170};
    for (int i = 0; i < 5; i++) {
        if (text[i] == ':') continue;
        cairo_save(cr);
        cairo_translate(cr, centers[i], -50);
        cairo_scale(cr, 1.12, 1);
        cairo_translate(cr, -30, 0);
        digit_path(cr, text[i]);
        cairo_restore(cr);
    }
    cairo_set_source_rgba(cr, 1, 1, 1, .94 * (1 - fade));
    cairo_stroke(cr);
    cairo_arc(cr, 0, -21, 11.5, 0, 2 * M_PI);
    cairo_new_sub_path(cr);
    cairo_arc(cr, 0, 21, 11.5, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void tick(uint64_t, void *data)
{
    struct lock_screen *self = data;
    if (self->authenticated) {
        event_stop(self->session.event);
        return;
    }
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(self->time, sizeof(self->time), "%H:%M", &local);
    timer_start(&self->clock, (60 - local.tm_sec) * 1000, 0);
    lock_update(self);
}

enum
{
    dot_step = 12,
    dot_radius = 4,
    pill_padding = 16
};

static void draw_lock(cairo_t *cr, double x, double y)
{
    cairo_new_path(cr);
    cairo_set_line_width(cr, 2);
    cairo_arc(cr, x, y - 2, 3.5, M_PI, M_PI * 2);
    cairo_stroke(cr);
    draw_rounded_rect(cr, x - 6, y - 2, 12, 9, 2);
    cairo_fill(cr);
}

static bool draw(void *data, cairo_t *cr, const char *output, int width, int height)
{
    struct lock_screen *self = data;
    draw_background(self, cr, output, width, height);
    struct component_style pill = *clock_get_style();
    size_t count = self->dots->len;
    uint32_t now = g_get_monotonic_time() / 1000;
    double progress = self->authenticated ? (now - self->unlock_start) / (double)unlock_ms : 0;
    double fade = smooth((progress - .86) / .14);
    bool zooming = false;
    if (animation_get_running(&self->motion)) {
        animation_update(&self->motion, now);
        self->width = animation_lerp(&self->motion, self->from, self->target);
    }
    pill.width = fmin(self->width, width - 2 * pill_padding);
    double step = count ? fmin(dot_step, (pill.width - 2 * pill_padding) / count) : 0;
    double y = pill.height / 2;
    cairo_save(cr);
    cairo_translate(cr, (width - pill.width) / 2, top_margin);
    component_draw_frame(cr, &pill);
    cairo_set_source_rgb(cr, .867, .867, .867);
    double center = pill.width / 2;
    if (self->failed) cairo_set_source_rgb(cr, 1, .38, .38);
    if (self->authenticated) {
        if (fade > 0) {
            struct clock_component clock = {0};
            time_t current = time(NULL);
            struct tm local;
            localtime_r(&current, &local);
            strftime(clock.time, sizeof(clock.time), "%I:%M", &local);
            cairo_push_group(cr);
            clock_draw(&clock, cr, pill.width, pill.height);
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr, fade);
        }
    } else if (!count)
        draw_lock(cr, center, y);
    else {
        cairo_new_path(cr);
        for (size_t i = 0; i < count; i++) {
            struct animation *dot = &g_array_index(self->dots, struct animation, i);
            if (animation_get_running(dot)) animation_update(dot, now);
            zooming |= animation_get_running(dot);
            double radius = animation_lerp(dot, 0, fmin(dot_radius, step * .35));
            cairo_new_sub_path(cr);
            cairo_arc(cr, center + (i - (count - 1) / 2.) * step, y, radius, 0, 2 * M_PI);
        }
        cairo_fill(cr);
    }
    cairo_restore(cr);
    draw_time(cr, self->time, width, height, progress, fade);
    return (self->authenticated && progress < 1) || zooming || animation_get_running(&self->motion);
}

static void clear(uint64_t, void *data)
{
    struct lock_screen *self = data;
    if (self->auth.job.thread) return;
    auth_clear(&self->auth);
    self->failed = false;
    lock_update(self);
}

static void on_verified(void *data, bool accepted)
{
    struct lock_screen *self = data;
    if (accepted) {
        self->authenticated = true;
        self->unlock_start = g_get_monotonic_time() / 1000;
        // Finish even if a sleeping output stops issuing frame callbacks.
        timer_start(&self->clock, unlock_ms + 40, 0);
        lock_update(self);
    } else {
        self->failed = true;
        timer_start(&self->clear, 1500, 0);
        lock_update(self);
    }
}

static void key(void *data, uint32_t sym, const char *text)
{
    struct lock_screen *self = data;
    if (!self->session.locked || self->session.finished || self->authenticated || self->auth.job.thread) return;
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        if (!self->auth.count) return;
        timer_stop(&self->clear);
        auth_update(&self->auth);
        return;
    }
    if (sym == XKB_KEY_Escape || *text == '\x15')
        auth_clear(&self->auth);
    else if (sym == XKB_KEY_BackSpace)
        auth_backspace(&self->auth);
    else if (*text && g_unichar_isprint(g_utf8_get_char(text)))
        auth_append(&self->auth, text);
    else
        return;
    self->failed = false;
    if (self->auth.count)
        timer_start(&self->clear, 15000, 0);
    else
        timer_stop(&self->clear);
    lock_update(self);
}

static void motion(void *, double, double)
{
}
static void leave(void *)
{
}
static void button(void *, uint32_t, uint32_t)
{
}
static void scroll(void *, double, bool)
{
}

bool lock_init(struct lock_screen *self, struct wayland *wayland, struct event *event, struct input *input)
{
    static const struct input_listener listener = {
        .motion = motion, .leave = leave, .button = button, .scroll = scroll, .key = key};
    *self = (struct lock_screen){.width = clock_get_style()->width, .target = clock_get_style()->width};
    input_set_listener(input, &listener, self);
    // Get seat capabilities and then the keymap before taking responsibility for unlocking.
    if (wl_display_roundtrip(wayland->display) < 0 || !input->keyboard || wl_display_roundtrip(wayland->display) < 0 ||
        !input->keys)
        return false;
    if (!auth_init(&self->auth, event, on_verified, self)) return false;
    if (!session_init(&self->session, wayland, event, draw, self)) {
        session_destroy(&self->session);
        auth_destroy(&self->auth);
        return false;
    }
    self->dots = g_array_new(FALSE, FALSE, sizeof(struct animation));
    timer_init(&self->clear, event, clear, self);
    timer_init(&self->clock, event, tick, self);
    tick(0, self);
    load_job_init(&self->wallpaper, event, load_backgrounds, NULL, backgrounds_ready, self);
    return true;
}

void lock_update(struct lock_screen *self)
{
    guint previous = self->dots->len;
    g_array_set_size(self->dots, self->auth.count);
    for (guint i = previous; i < self->dots->len; i++)
        animation_init(&g_array_index(self->dots, struct animation, i), 120);

    double target = fmax(clock_get_style()->width, 2 * pill_padding + self->auth.count * dot_step);
    if (target != self->target) {
        self->from = self->width;
        self->target = target;
        animation_init(&self->motion, self->authenticated ? unlock_ms : 350);
    }
    session_update(&self->session);
}

void lock_destroy(struct lock_screen *self)
{
    session_destroy(&self->session);
    timer_destroy(&self->clear);
    timer_destroy(&self->clock);
    g_array_unref(self->dots);
    auth_destroy(&self->auth);
    if (self->wallpaper.thread) self->images = load_job_destroy(&self->wallpaper);
    if (self->images) g_hash_table_unref(self->images);
    *self = (struct lock_screen){0};
}
