#include "home.h"
#include "core/draw.h"

#include "service/playback.h"

static const struct component_style style = {
    .width = 460,
    .height = 90,
    .radius = 20,
    .background = {0, 0, 0},
};

enum
{
    PADDING = 24,
    ROW_HEIGHT = 49,
    COVER_SIZE = 28,
    DOT_CENTER = 46
};

static double row_top(double height)
{
    return (height - ROW_HEIGHT) / 2;
}

static void draw_clock(const struct clock_component *clock, cairo_t *cr, double width, double height)
{
    PangoLayout *time = draw_text_layout(cr, clock_get_time(clock), "Inter Bold 24px");
    PangoLayout *date = draw_text_layout(cr, clock_get_date(clock), "Inter Bold 10px");
    int time_height, date_height;
    pango_layout_get_pixel_size(time, NULL, &time_height);
    pango_layout_get_pixel_size(date, NULL, &date_height);
    double top = (height - time_height - date_height - 2) / 2;
    cairo_save(cr);
    cairo_rectangle(cr, PADDING, 0, width / 2 - PADDING - 6, height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    cairo_move_to(cr, PADDING, top);
    pango_cairo_show_layout(cr, time);
    cairo_set_source_rgb(cr, 0.533, 0.533, 0.533);
    cairo_move_to(cr, PADDING, top + time_height + 2);
    pango_cairo_show_layout(cr, date);
    cairo_restore(cr);
    g_object_unref(time);
    g_object_unref(date);
}

static void draw_media(const struct playback *player, cairo_t *cr, double left, double right, double top)
{
    draw_cover(cr, player->cover, right - COVER_SIZE, top, COVER_SIZE, 4);
    const char *title = player->info.title[0] ? player->info.title : "No media";
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_label(cr, title, "Inter Bold 11px", left, top, right - left - COVER_SIZE - 8, COVER_SIZE, PANGO_ALIGN_RIGHT);
}

static void draw_separator(cairo_t *cr, double left, double right, double y)
{
    cairo_pattern_t *fade = cairo_pattern_create_linear(left, 0, right, 0);
    cairo_pattern_add_color_stop_rgba(fade, 0, 0.867, 0.867, 0.867, 0);
    cairo_pattern_add_color_stop_rgba(fade, 0.5, 0.867, 0.867, 0.867, 0.16);
    cairo_pattern_add_color_stop_rgba(fade, 0.92, 0.867, 0.867, 0.867, 0.25);
    cairo_pattern_add_color_stop_rgba(fade, 1, 0.867, 0.867, 0.867, 0);
    cairo_set_source(cr, fade);
    cairo_pattern_destroy(fade);
    cairo_rectangle(cr, left, y, right - left, 1);
    cairo_fill(cr);
}

void home_init(struct home *self, const struct clock_component *clock, const char *workspace,
               const struct playback *player)
{
    self->player = player;
    self->clock = clock;
    workspace_init(&self->workspace, workspace);
}

void home_update(struct home *self, uint32_t time)
{
    workspace_update(&self->workspace, time);
}

void home_destroy(struct home *self)
{
    workspace_destroy(&self->workspace);
    self->clock = NULL;
    self->player = NULL;
}

void home_set_workspace(struct home *self, const char *name, bool animate)
{
    workspace_set_active(&self->workspace, name, animate);
}

const struct component_style *home_get_style(void)
{
    return &style;
}

const struct workspace_component *home_get_workspace(const struct home *self)
{
    return &self->workspace;
}

int home_get_hit(const struct home *self, double width, double height, double x, double y)
{
    double top = row_top(height);
    if (x >= PADDING && x < width / 2 - 6 && y >= 0 && y < height) return HOME_CLOCK;
    if (x >= width / 2 && x < width - PADDING && y >= top && y < top + COVER_SIZE) return HOME_MEDIA;
    return workspace_get_hit(&self->workspace, width, top + DOT_CENTER, x, y);
}

void home_draw(const struct home *self, cairo_t *cr, double width, double height)
{
    double left = width / 2;
    double right = width - PADDING;
    double top = row_top(height);
    draw_clock(self->clock, cr, width, height);
    if (right - left < COVER_SIZE) return;
    draw_media(self->player, cr, left, right, top);
    draw_separator(cr, left, right, top + 35);
    workspace_draw_dots(&self->workspace, cr, width, top + DOT_CENTER);
}
