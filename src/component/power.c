#include "power.h"
#include "core/draw.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static const struct component_style style = {.width = 400, .height = 150, .radius = 24};
static const char *const labels[] = {"Suspend", "Restart", "Shutdown", "Lock", "Windows"};
enum
{
    padding = 20,
    button_size = 42,
    gap = 18,
    icon_size = 20,
    uptime_height = 15,
    label_height = 17
};

struct row
{
    double scale, left, step, radius;
};

static struct row layout(double width, double height)
{
    double span = POWER_ACTION_COUNT * button_size + (POWER_ACTION_COUNT - 1) * gap;
    double vertical = height - 2 * (padding + label_height);
    double scale = fmin(1, fmin((width - 2 * padding) / span, vertical / button_size));
    double radius = button_size * scale / 2;
    return (struct row){scale, (width - span * scale) / 2 + radius, (button_size + gap) * scale, radius};
}

static void update_uptime(struct power_panel *self)
{
    uint64_t seconds = power_service_uptime(), minutes = seconds / 60, hours = minutes / 60;
    if (hours >= 24)
        g_snprintf(self->uptime, sizeof(self->uptime), "Up %" PRIu64 " d %" PRIu64 " h", hours / 24, hours % 24);
    else if (hours)
        g_snprintf(self->uptime, sizeof(self->uptime), "Up %" PRIu64 " h %" PRIu64 " min", hours, minutes % 60);
    else if (minutes)
        g_snprintf(self->uptime, sizeof(self->uptime), "Up %" PRIu64 " min", minutes);
    else
        g_snprintf(self->uptime, sizeof(self->uptime), "Up %" PRIu64 " sec", seconds);
    uint64_t unit = hours >= 24 ? 3600 : minutes ? 60 : 1;
    timer_start(&self->timer, (unit - seconds % unit) * 1000, 0);
}

static void tick(uint64_t, void *data)
{
    struct power_panel *self = data;
    update_uptime(self);
    self->redraw(self->data);
}

static void complete(void *data, const char *error)
{
    struct power_panel *self = data;
    self->error = error;
    self->finished(self->data, !error);
    self->restore = false;
}

void power_init(struct power_panel *self, struct event *event, void (*redraw)(void *), void (*finished)(void *, bool),
                void *data)
{
    *self = (struct power_panel){.redraw = redraw, .finished = finished, .data = data};
    power_service_init(&self->service, event, complete, self);
    timer_init(&self->timer, event, tick, self);
}

void power_update(struct power_panel *self, uint32_t time)
{
    if (!animation_get_running(&self->motion)) return;
    animation_update(&self->motion, time);
    for (int i = 0; i < POWER_ACTION_COUNT; i++)
        self->highlight[i] = animation_lerp(&self->motion, self->from[i], i == (int)self->selected);
}

void power_destroy(struct power_panel *self)
{
    timer_destroy(&self->timer);
    power_service_destroy(&self->service);
    *self = (struct power_panel){0};
}

const struct component_style *power_get_style(void)
{
    return &style;
}

void power_open(struct power_panel *self)
{
    if (!self->restore && !power_service_busy(&self->service)) {
        self->selected = POWER_SHUTDOWN;
        self->error = NULL;
    }
    self->restore = false;
    animation_destroy(&self->motion);
    for (int i = 0; i < POWER_ACTION_COUNT; i++) self->highlight[i] = i == (int)self->selected;
    update_uptime(self);
}

void power_close(struct power_panel *self)
{
    timer_stop(&self->timer);
}

int power_hit(const struct power_panel *self, double width, double height, double x, double y)
{
    if (power_service_busy(&self->service)) return 0;
    struct row row = layout(width, height);
    if (row.scale < .35) return 0;
    for (int i = 0; i < POWER_ACTION_COUNT; i++) {
        double dx = x - (row.left + i * row.step), dy = y - height / 2;
        if (dx * dx + dy * dy <= row.radius * row.radius) return i + 1;
    }
    return 0;
}

bool power_hover(struct power_panel *self, int hit)
{
    if (!hit || power_service_busy(&self->service) || hit - 1 == (int)self->selected) return false;
    self->selected = hit - 1;
    self->error = NULL;
    memcpy(self->from, self->highlight, sizeof(self->from));
    animation_init(&self->motion, 350);
    return true;
}

bool power_activate(struct power_panel *self, int hit)
{
    if (!hit || power_service_busy(&self->service)) return false;
    power_hover(self, hit);
    self->error = NULL;
    self->restore = self->selected == POWER_SUSPEND || self->selected == POWER_LOCK || self->selected == POWER_WINDOWS;
    power_service_update(&self->service, self->selected);
    return self->restore;
}

bool power_key(struct power_panel *self, uint32_t sym)
{
    if (sym == XKB_KEY_Escape) return true;
    if (power_service_busy(&self->service)) return false;
    switch (sym) {
    case XKB_KEY_Left:
    case XKB_KEY_h:
    case XKB_KEY_H:
        power_hover(self, 1 + (self->selected + POWER_ACTION_COUNT - 1) % POWER_ACTION_COUNT);
        break;
    case XKB_KEY_Right:
    case XKB_KEY_l:
    case XKB_KEY_L:
        power_hover(self, 1 + (self->selected + 1) % POWER_ACTION_COUNT);
        break;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        return power_activate(self, self->selected + 1);
    default:
        if (sym >= XKB_KEY_1 && sym <= XKB_KEY_5) return power_activate(self, sym - XKB_KEY_1 + 1);
        if (sym >= XKB_KEY_KP_1 && sym <= XKB_KEY_KP_5) return power_activate(self, sym - XKB_KEY_KP_1 + 1);
    }
    return false;
}

static void draw_icon(cairo_t *cr, enum power_action action, double x, double y, double size)
{
    cairo_save(cr);
    cairo_translate(cr, x - size / 2, y - size / 2);
    cairo_scale(cr, size / 24, size / 24);
    cairo_set_line_width(cr, 1.8);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr);
    switch (action) {
    case POWER_SUSPEND:
        cairo_move_to(cr, 16, 3);
        cairo_curve_to(cr, 10, 3, 7, 8, 8.5, 13);
        cairo_curve_to(cr, 10, 18, 15, 19.5, 20.3, 17);
        cairo_curve_to(cr, 17, 24, 6.3, 24, 3.8, 15.3);
        cairo_curve_to(cr, 1.8, 9, 7.6, 2, 16, 3);
        cairo_close_path(cr);
        cairo_fill(cr);
        break;
    case POWER_LOCK:
        cairo_arc(cr, 12, 9, 5.5, M_PI, 2 * M_PI);
        cairo_stroke(cr);
        draw_rounded_rect(cr, 5, 9, 14, 12, 2);
        cairo_stroke(cr);
        cairo_move_to(cr, 12, 13.5);
        cairo_line_to(cr, 12, 16.5);
        cairo_stroke(cr);
        break;
    case POWER_REBOOT:
        cairo_arc(cr, 12, 12, 7.7, -.65, 4.86);
        cairo_stroke(cr);
        cairo_move_to(cr, 10.5, 1.5);
        cairo_line_to(cr, 13.7, 4.4);
        cairo_line_to(cr, 10.5, 7.3);
        cairo_stroke(cr);
        break;
    case POWER_SHUTDOWN:
        cairo_arc(cr, 12, 12.5, 7.5, -.96, 4.10);
        cairo_stroke(cr);
        cairo_move_to(cr, 12, 3);
        cairo_line_to(cr, 12, 11.5);
        cairo_stroke(cr);
        break;
    case POWER_WINDOWS:
        cairo_rectangle(cr, 4, 4, 7, 7);
        cairo_rectangle(cr, 13, 4, 7, 7);
        cairo_rectangle(cr, 4, 13, 7, 7);
        cairo_rectangle(cr, 13, 13, 7, 7);
        cairo_fill(cr);
        break;
    default:
        break;
    }
    cairo_restore(cr);
}

void power_draw(const struct power_panel *self, cairo_t *cr, double width, double height)
{
    struct row row = layout(width, height);
    if (row.scale < .35) return;
    double inner = width - 2 * padding;
    cairo_set_source_rgb(cr, .533, .533, .533);
    draw_label(cr, self->uptime, "Inter Bold 10px", padding, padding, inner, uptime_height, PANGO_ALIGN_CENTER);
    const char *message = self->error                          ? self->error
                          : power_service_busy(&self->service) ? "Requesting…"
                                                               : labels[self->selected];
    cairo_set_source_rgb(cr, .867, .867, .867);
    draw_label(cr, message, "Inter Bold 12px", padding, height - padding - label_height, inner, label_height,
               PANGO_ALIGN_CENTER);
    for (int i = 0; i < POWER_ACTION_COUNT; i++) {
        double x = row.left + i * row.step, y = height / 2;
        double t = self->highlight[i];
        double bg = (0x20 + (0xff - 0x20) * t) / 255.;
        double fg = (0xaa + (0x11 - 0xaa) * t) / 255.;
        cairo_new_path(cr);
        cairo_arc(cr, x, y, row.radius, 0, 2 * M_PI);
        cairo_set_source_rgb(cr, bg, bg, bg);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, fg, fg, fg);
        draw_icon(cr, i, x, y, icon_size * row.scale);
    }
}
