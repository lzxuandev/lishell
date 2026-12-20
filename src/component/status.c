#include "status.h"
#include "core/draw.h"

#include <math.h>
#include <stdio.h>

enum
{
    WIFI,
    BLUETOOTH,
    BATTERY
};
enum
{
    DIAMETER = 34,
    GAP = 6
};

static void draw_wifi(cairo_t *cr)
{
    cairo_set_source_rgb(cr, 0xd9 / 255., 0xa0 / 255., 0x9a / 255.);
    cairo_move_to(cr, 5, 13);
    cairo_curve_to(cr, 15, 5, 25, 5, 35, 13);
    cairo_line_to(cr, 20, 32);
    cairo_close_path(cr);
    cairo_fill(cr);

    cairo_move_to(cr, 8, 6);
    cairo_line_to(cr, 33, 33);
    cairo_save(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, 7);
    cairo_stroke_preserve(cr);
    cairo_restore(cr);
    cairo_set_line_width(cr, 3);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_stroke(cr);
}

static void draw_bluetooth(cairo_t *cr)
{
    cairo_set_source_rgb(cr, 0xa5 / 255., 0xbc / 255., 0xd4 / 255.);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_move_to(cr, 18, 4);
    cairo_line_to(cr, 31, 15);
    cairo_line_to(cr, 24, 20);
    cairo_line_to(cr, 31, 25);
    cairo_line_to(cr, 18, 36);
    cairo_line_to(cr, 18, 25);
    cairo_line_to(cr, 13, 30);
    cairo_line_to(cr, 10, 26);
    cairo_line_to(cr, 17, 20);
    cairo_line_to(cr, 10, 14);
    cairo_line_to(cr, 13, 10);
    cairo_line_to(cr, 18, 15);
    cairo_close_path(cr);
    cairo_move_to(cr, 22, 12);
    cairo_line_to(cr, 22, 17);
    cairo_line_to(cr, 25, 15);
    cairo_close_path(cr);
    cairo_move_to(cr, 22, 23);
    cairo_line_to(cr, 22, 28);
    cairo_line_to(cr, 25, 25);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void draw_battery(cairo_t *cr, int percentage)
{
    cairo_set_source_rgb(cr, 0xe5 / 255., 0xcf / 255., 0x91 / 255.);
    draw_rounded_rect(cr, 7, 12, 17, 10, 3);
    cairo_fill(cr);
    draw_rounded_rect(cr, 25, 15, 2, 4, 1);
    cairo_fill(cr);

    char number[4];
    snprintf(number, sizeof(number), "%d", percentage);
    PangoLayout *text = draw_text_layout(cr, number, "Inter Bold 7px");
    int width;
    pango_layout_get_size(text, &width, NULL);
    double w = (double)width / PANGO_SCALE;
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_translate(cr, 15.5, 19.5);
    if (w > 15) cairo_scale(cr, 15 / w, 1);
    cairo_move_to(cr, -w / 2, -(double)pango_layout_get_baseline(text) / PANGO_SCALE);
    pango_cairo_show_layout(cr, text);
    g_object_unref(text);
}

static void on_draw(struct surface *surface, cairo_t *cr)
{
    struct status_component *self = surface->data;
    double right = surface->width;
    for (int i = BATTERY; i >= WIFI; i--) {
        double scale = self->items[i].scale;
        if (scale <= 0) continue;
        cairo_save(cr);
        cairo_translate(cr, right - DIAMETER * scale, DIAMETER * (1 - scale) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_arc(cr, 17, 17, 17, 0, 2 * M_PI);
        cairo_fill(cr);
        if (i == BATTERY) {
            draw_battery(cr, self->percentage);
        } else {
            const double size = 18;
            cairo_translate(cr, (DIAMETER - size) / 2, (DIAMETER - size) / 2);
            cairo_scale(cr, size / 40, size / 40);
            if (i == WIFI)
                draw_wifi(cr);
            else
                draw_bluetooth(cr);
        }
        cairo_restore(cr);
        right -= (DIAMETER + GAP) * scale;
    }
    if (animation_get_running(&self->motion)) surface_reframe(surface);
}

static void on_frame(struct surface *surface, uint32_t time)
{
    struct status_component *self = surface->data;
    animation_update(&self->motion, time);
    unsigned count = 0;
    for (unsigned i = 0; i < G_N_ELEMENTS(self->items); i++) {
        count += self->items[i].visible;
        self->items[i].scale = animation_lerp(&self->motion, self->items[i].from, self->items[i].visible);
    }
    // Grow before drawing new circles, but retain space for outgoing circles until they disappear.
    unsigned width = count ? count * DIAMETER + (count - 1) * GAP : 1;
    if (width > surface->width || (width < surface->width && !animation_get_running(&self->motion)))
        surface_set_size(surface, width, DIAMETER);
    surface_update(surface);
}

static void sync_indicators(struct status_component *self)
{
    const struct devices *devices = self->devices;
    const BatteryService *battery = &devices->battery;
    const GArray *bt = devices->bluetooth.devices;
    // The Bluetooth service sorts connected devices first.
    bool visible[] = {
        [WIFI] = network_disconnected(&devices->network),
        [BLUETOOTH] = bt && bt->len && g_array_index(bt, BluetoothDevice, 0).connected,
        [BATTERY] = battery->present && battery->state == 2, // UPower: discharging, not plugged in and full.
    };
    bool changed = false;
    for (unsigned i = 0; i < G_N_ELEMENTS(self->items); i++) {
        bool show = visible[i] && !self->special.active;
        if (self->items[i].visible != show) changed = true;
        self->items[i].visible = show;
    }
    int percentage = visible[BATTERY] ? lround(battery->percentage) : self->percentage;
    if (!changed && percentage == self->percentage) return;
    self->percentage = percentage;
    if (changed) {
        for (unsigned i = 0; i < G_N_ELEMENTS(self->items); i++) self->items[i].from = self->items[i].scale;
        animation_init(&self->motion, 350);
    }
    surface_update(&self->surface);
}

static void on_change(void *data, enum system_change)
{
    sync_indicators(data);
}

static void on_special(void *data, bool)
{
    sync_indicators(data);
}

void status_init(struct status_component *self, struct wayland *wayland, struct devices *devices,
                 struct event *event)
{
    *self = (struct status_component){.devices = devices, .listener = {.changed = on_change, .data = self}};
    struct surface *surface = &self->surface;
    surface_init_named(surface, wayland, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "lishell-status");
    surface_set_listener(surface, on_frame, on_draw, self);
    surface_set_size(surface, 1, DIAMETER);
    surface_set_anchor(surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    surface_set_margin(surface, 4, 8, 0, 0);
    // Anchor to the monitor edge, not below the island's reserved row.
    surface_set_exclusive_zone(surface, -1);
    surface_set_keyboard(surface, KEYBOARD_NONE);
    surface_set_mouse_region(surface, 0, 0, 0, 0, 0);
    special_workspace_init(&self->special, event, surface, on_special, self);
    wl_surface_commit(surface->wl_surface);
    devices_listen(devices, &self->listener);
    sync_indicators(self);
}

void status_destroy(struct status_component *self)
{
    devices_unlisten(self->devices, &self->listener);
    special_workspace_destroy(&self->special);
    surface_destroy(&self->surface);
    *self = (struct status_component){0};
}
