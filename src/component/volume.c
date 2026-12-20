#include "volume.h"
#include "core/draw.h"
#include "service/audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct component_style style = {
    .width = 180,
    .height = 34,
    .radius = 18,
    .background = {0, 0, 0},
};

enum
{
    padding = 18,
    icon_size = 18,
    gap = 8,
    bar_height = 4
};

static void on_audio(void *data, bool initial)
{
    struct volume_component *self = data;
    self->percent = audio_get_volume();
    self->muted = audio_get_muted();
    self->target = self->muted ? 0 : fmin(1, (double)self->percent / AUDIO_MAX_VOLUME);
    bool handled = self->on_audio_changed(self->data);
    if (initial || handled) {
        animation_destroy(&self->fill);
        self->progress = self->target;
        if (initial && self->pending) {
            char *argument = self->pending;
            self->pending = NULL;
            volume_request(self, argument);
            free(argument);
        }
        return;
    }
    self->start = self->progress;
    animation_init(&self->fill, 200);
    volume_set_visible(self, true);
}

static void on_timeout(uint64_t, void *data)
{
    volume_set_visible(data, false);
}

static void on_frame(struct surface *surface, uint32_t time)
{
    volume_update(surface->data, time);
    surface_update(surface);
}

static void on_draw(struct surface *surface, cairo_t *cr)
{
    struct volume_component *self = surface->data;
    if (animation_get_running(&self->motion) || animation_get_running(&self->fill)) surface_reframe(surface);
    struct component_style layout = style;
    double scale = self->compact_width == 0 ? self->opacity : 1;
    if (self->compact_width != 0)
        layout.width = self->compact_width + (style.width - self->compact_width) * self->opacity;
    double x = (surface->width - layout.width * scale) / 2;
    if (self->visible && self->opacity > 0 && lround(layout.width * scale) > 0 && lround(layout.height * scale) > 0)
        surface_set_mouse_region(surface, lround(x), 0, lround(layout.width * scale), lround(layout.height * scale),
                                 lround(layout.radius * scale));
    else
        surface_set_mouse_region(surface, 0, 0, 0, 0, 0);
    if (self->opacity <= 0) return;
    cairo_translate(cr, x, 0);
    cairo_scale(cr, scale, scale);
    cairo_push_group(cr);
    cairo_save(cr);
    component_draw_frame(cr, &layout);
    volume_draw(self, cr, layout.width, layout.height);
    cairo_restore(cr);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, self->opacity);
}

void volume_init(struct volume_component *self, struct event *event, struct wayland *wayland, int margin,
                 double compact_width, void (*on_visibility)(void *, bool), bool (*on_audio_changed)(void *), void *data)
{
    *self = (struct volume_component){.compact_width = compact_width, .on_visibility = on_visibility,
                                      .on_audio_changed = on_audio_changed, .data = data};
    timer_init(&self->timer, event, on_timeout, self);
    struct surface *overlay = &self->overlay;
    surface_init(overlay, wayland, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
    surface_set_listener(overlay, on_frame, on_draw, self);
    surface_set_size(overlay, style.width, style.height);
    surface_set_anchor(overlay, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    surface_set_margin(overlay, margin, 0, 0, 0);
    surface_set_exclusive_zone(overlay, -1);
    surface_set_mouse_region(overlay, 0, 0, 0, 0, 0);
    wl_surface_commit(overlay->wl_surface);
    audio_init(event, on_audio, self);
}

void volume_update(struct volume_component *self, uint32_t time)
{
    if (animation_get_running(&self->motion)) {
        animation_update(&self->motion, time);
        self->opacity = animation_lerp(&self->motion, self->from, self->visible);
        if (!animation_get_running(&self->motion)) {
            if (self->visible)
                timer_start(&self->timer, 1500, 0);
            else
                self->on_visibility(self->data, false);
        }
    }
    if (!animation_get_running(&self->fill)) return;
    animation_update(&self->fill, time);
    self->progress = animation_lerp(&self->fill, self->start, self->target);
}

void volume_destroy(struct volume_component *self)
{
    audio_destroy();
    timer_destroy(&self->timer);
    surface_destroy(&self->overlay);
    free(self->pending);
    *self = (struct volume_component){0};
}

void volume_set_visible(struct volume_component *self, bool visible)
{
    if (visible)
        self->on_visibility(self->data, true);
    else
        self->scroll_remainder = 0;
    if (visible != self->visible) {
        timer_stop(&self->timer);
        self->visible = visible;
        self->from = self->opacity;
        animation_init(&self->motion, 350);
    } else if (!visible) {
        return;
    } else if (!animation_get_running(&self->motion)) {
        timer_start(&self->timer, 1500, 0);
    }
    surface_update(&self->overlay);
}

void volume_request(struct volume_component *self, const char *argument)
{
    if (!audio_is_ready()) {
        // A startup IPC request can arrive before PipeWire reports its first sink.
        free(self->pending);
        self->pending = strdup(argument);
    } else if (!strcmp(argument, "toggle")) {
        audio_toggle_mute();
    } else if (!strcmp(argument, "mute") || !strcmp(argument, "unmute")) {
        audio_set_muted(*argument == 'm');
    } else if (*argument) {
        long value = strtol(argument, NULL, 10);
        if (*argument == '+' || *argument == '-') value += self->percent;
        audio_set_volume(CLAMP(value, 0, AUDIO_MAX_VOLUME));
    }
    volume_set_visible(self, true);
}

void volume_scroll(struct volume_component *self, double delta, bool discrete)
{
    if (!audio_is_ready()) return;
    // A wheel detent is 5%; retain fractional changes from smooth scrolling.
    double change = discrete ? -delta * 5 : self->scroll_remainder - delta / 2;
    double whole = trunc(change);
    self->scroll_remainder = change - whole;
    if (whole != 0) {
        audio_set_volume(CLAMP(self->percent + whole, 0, AUDIO_MAX_VOLUME));
        volume_set_visible(self, true);
    }
}

static void draw_speaker(cairo_t *cr, double y, int percent, bool muted)
{
    cairo_save(cr);
    cairo_translate(cr, padding, y);
    cairo_scale(cr, icon_size / 24.0, icon_size / 24.0);
    cairo_set_line_width(cr, 1.7);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(cr);
    cairo_move_to(cr, 3, 9);
    cairo_line_to(cr, 7, 9);
    cairo_line_to(cr, 13, 4);
    cairo_line_to(cr, 13, 20);
    cairo_line_to(cr, 7, 15);
    cairo_line_to(cr, 3, 15);
    cairo_close_path(cr);
    cairo_fill(cr);
    if (muted) {
        cairo_move_to(cr, 17, 9);
        cairo_line_to(cr, 22, 15);
        cairo_move_to(cr, 22, 9);
        cairo_line_to(cr, 17, 15);
        cairo_stroke(cr);
    } else {
        if (percent > 0) {
            cairo_arc(cr, 12, 12, 6, -M_PI / 4, M_PI / 4);
            cairo_stroke(cr);
        }
        if (percent > 50) {
            cairo_arc(cr, 12, 12, 10, -M_PI / 4, M_PI / 4);
            cairo_stroke(cr);
        }
    }
    cairo_restore(cr);
}

void volume_draw(const struct volume_component *self, cairo_t *cr, double width, double height)
{
    height = fmin(height, style.height);
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    if (!audio_is_ready()) {
        draw_label(cr, "No audio", "Inter Bold 13px", padding, 0, width - 2 * padding, height, PANGO_ALIGN_CENTER);
        return;
    }
    draw_speaker(cr, (height - icon_size) / 2, self->percent, self->muted);
    const double label_width = 30;
    double x = padding + icon_size + gap;
    double y = (height - bar_height) / 2;
    double length = width - x - gap - label_width - padding;
    if (length <= 0) return;
    draw_rounded_rect(cr, x, y, length, bar_height, bar_height / 2);
    cairo_set_source_rgba(cr, 0.867, 0.867, 0.867, 0.2);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    if (self->progress > 0) {
        draw_rounded_rect(cr, x, y, length * self->progress, bar_height, bar_height / 2);
        cairo_fill(cr);
    }
    if (!self->muted) {
        char label[16];
        snprintf(label, sizeof(label), "%d", self->percent);
        draw_label(cr, label, "Inter Bold 13px", width - padding - label_width, 0, label_width, height,
                   PANGO_ALIGN_RIGHT);
    }
}
