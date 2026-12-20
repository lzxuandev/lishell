#include "capture.h"
#include "core/draw.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

enum cap_icon
{
    ICON_CAMERA,
    ICON_VIDEO,
    ICON_SCAN,
    ICON_LASSO,
    ICON_WINDOW,
    ICON_MONITOR,
    ICON_OCR,
    ICON_PICKER,
    ICON_SOUND,
    ICON_MUTED,
    ICON_CLOSE,
    ICON_STOP,
    ICON_CHECK,
    ICON_COUNT
};
enum
{
    MODE_SHOT = CAP_ACTIONS,
    MODE_VIDEO,
    AUDIO,
    CLOSE,
    STOP
};

enum
{
    SHOT_WIDTH = 345,
    VIDEO_WIDTH = 314,
    HEIGHT = 54
};
static const struct component_style record_style = {.width = 104, .height = 34, .radius = 17};
static const struct component_style notice_style = {.width = 180, .height = 34, .radius = 17};

struct button
{
    int id;
    enum cap_icon icon;
    double x, size;
};

/*
 * Icon geometry: Lucide v0.456.0 (https://lucide.dev), viewBox 0 0 24 24.
 * Lucide is distributed under the ISC License:
 * Copyright (c) for portions of Lucide are held by Cole Bemis 2013-2022 as part
 * of Feather (MIT). All other copyright (c) for Lucide are held by Lucide
 * Contributors 2022. Permission to use, copy, modify, and/or distribute this
 * software for any purpose with or without fee is hereby granted.
 */
static const char *const icon_paths[ICON_COUNT][7] = {
    [ICON_CAMERA] = {"M14.5 4h-5L7 7H4a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2V9a2 2 0 0 0-2-2h-3l-2.5-3z",
                     "M15 13a3 3 0 1 1-6 0a3 3 0 1 1 6 0z"},
    [ICON_VIDEO] = {"m16 13 5.223 3.482a.5.5 0 0 0 .777-.416V7.87a.5.5 0 0 0-.752-.432L16 10.5",
                    "M4 6h10a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2z"},
    [ICON_SCAN] = {"M3 7V5a2 2 0 0 1 2-2h2", "M17 3h2a2 2 0 0 1 2 2v2", "M21 17v2a2 2 0 0 1-2 2h-2",
                   "M7 21H5a2 2 0 0 1-2-2v-2"},
    [ICON_LASSO] = {"M7 22a5 5 0 0 1-2-4",
                    "M3.3 14A6.8 6.8 0 0 1 2 10c0-4.4 4.5-8 10-8s10 3.6 10 8-4.5 8-10 8a12 12 0 0 1-5-1",
                    "M5 18a2 2 0 1 0 0-4 2 2 0 0 0 0 4z"},
    [ICON_WINDOW] = {"M4 4h16a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2z", "M10 4v4", "M2 8h20",
                     "M6 4v4"},
    [ICON_MONITOR] = {"M4 3h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z", "M8 21h8", "M12 17v4"},
    [ICON_OCR] = {"M3 7V5a2 2 0 0 1 2-2h2", "M17 3h2a2 2 0 0 1 2 2v2", "M21 17v2a2 2 0 0 1-2 2h-2",
                  "M7 21H5a2 2 0 0 1-2-2v-2", "M7 8h8", "M7 12h10", "M7 16h6"},
    [ICON_PICKER] = {"m2 22 1-1h3l9-9", "M3 21v-3l9-9",
                     "m15 6 3.4-3.4a2.1 2.1 0 1 1 3 3L18 9l.4.4a2.1 2.1 0 1 1-3 3l-3.8-3.8a2.1 2.1 0 1 1 3-3l.4.4Z"},
    [ICON_SOUND] = {"M11 4.702a.705.705 0 0 0-1.203-.498L6.413 7.587A1.4 1.4 0 0 1 5.416 8H3a1 1 0 0 0-1 1v6a1 1 0 0 0 "
                    "1 1h2.416a1.4 1.4 0 0 1 .997.413l3.383 3.384A.705.705 0 0 0 11 19.298z",
                    "M16 9a5 5 0 0 1 0 6", "M19.364 18.364a9 9 0 0 0 0-12.728"},
    [ICON_MUTED] = {"M11 4.702a.705.705 0 0 0-1.203-.498L6.413 7.587A1.4 1.4 0 0 1 5.416 8H3a1 1 0 0 0-1 1v6a1 1 0 0 0 "
                    "1 1h2.416a1.4 1.4 0 0 1 .997.413l3.383 3.384A.705.705 0 0 0 11 19.298z",
                    "M22 9l-6 6", "M16 9l6 6"},
    [ICON_CLOSE] = {"M18 6 6 18", "m6 6 12 12"},
    [ICON_STOP] = {"M5 3h14a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z"},
    [ICON_CHECK] = {"M20 6 9 17l-5-5"}};

static bool command_letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static void skip_separator(const char **cursor)
{
    while (**cursor == ' ' || **cursor == ',' || **cursor == '\t' || **cursor == '\n' || **cursor == '\r') (*cursor)++;
}

static double read_number(const char **cursor)
{
    skip_separator(cursor);
    char *end = NULL;
    double value = strtod(*cursor, &end);
    if (end == *cursor) return 0;
    *cursor = end;
    return value;
}

static void svg_arc(cairo_t *cr, double rx, double ry, double rotation, bool large, bool sweep, double x1, double y1,
                    double x2, double y2)
{
    if (rx == 0 || ry == 0) {
        cairo_line_to(cr, x2, y2);
        return;
    }
    rx = fabs(rx);
    ry = fabs(ry);
    double phi = rotation * M_PI / 180.0;
    double cosphi = cos(phi), sinphi = sin(phi);
    double dx = (x1 - x2) / 2.0, dy = (y1 - y2) / 2.0;
    double x1p = cosphi * dx + sinphi * dy;
    double y1p = -sinphi * dx + cosphi * dy;
    double lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1) {
        double scale = sqrt(lambda);
        rx *= scale;
        ry *= scale;
    }
    double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    double coefficient = (large == sweep ? -1 : 1) * (den > 0 ? sqrt(fmax(0, num / den)) : 0);
    double cxp = coefficient * rx * y1p / ry;
    double cyp = -coefficient * ry * x1p / rx;
    double cx = cosphi * cxp - sinphi * cyp + (x1 + x2) / 2.0;
    double cy = sinphi * cxp + cosphi * cyp + (y1 + y2) / 2.0;
    double ux = (x1p - cxp) / rx, uy = (y1p - cyp) / ry;
    double vx = (-x1p - cxp) / rx, vy = (-y1p - cyp) / ry;
    double start = atan2(uy, ux);
    double delta = atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    if (!sweep && delta > 0)
        delta -= 2 * M_PI;
    else if (sweep && delta < 0)
        delta += 2 * M_PI;
    // All Lucide arcs used here are circular; keeping user coordinates avoids
    // transform-induced spurious joins from Cairo's current point.
    if (delta >= 0)
        cairo_arc(cr, cx, cy, (rx + ry) / 2.0, start, start + delta);
    else
        cairo_arc_negative(cr, cx, cy, (rx + ry) / 2.0, start, start + delta);
}

static void svg_path(cairo_t *cr, const char *d)
{
    const char *p = d;
    double x = 0, y = 0, start_x = 0, start_y = 0;
    double last_cx = 0, last_cy = 0;
    bool cubic = false;
    char command = 0;
    while (*p) {
        skip_separator(&p);
        if (!*p) break;
        if (command_letter(*p))
            command = *p++;
        else if (!command)
            break;
        bool relative = command >= 'a' && command <= 'z';
        char upper = relative ? command - 'a' + 'A' : command;
        if (upper == 'Z') {
            cairo_close_path(cr);
            x = start_x;
            y = start_y;
            command = 0;
            continue;
        }
        if (upper == 'M') {
            double nx = read_number(&p), ny = read_number(&p);
            if (relative) {
                nx += x;
                ny += y;
            }
            cairo_move_to(cr, nx, ny);
            x = start_x = nx;
            y = start_y = ny;
            cubic = false;
            command = relative ? 'l' : 'L';
        } else if (upper == 'L') {
            double nx = read_number(&p), ny = read_number(&p);
            if (relative) {
                nx += x;
                ny += y;
            }
            cairo_line_to(cr, nx, ny);
            cubic = false;
            x = nx;
            y = ny;
        } else if (upper == 'H') {
            double nx = read_number(&p);
            if (relative) nx += x;
            cairo_line_to(cr, nx, y);
            x = nx;
        } else if (upper == 'V') {
            double ny = read_number(&p);
            if (relative) ny += y;
            cairo_line_to(cr, x, ny);
            y = ny;
        } else if (upper == 'C') {
            double x1 = read_number(&p), y1 = read_number(&p);
            double x2 = read_number(&p), y2 = read_number(&p);
            double nx = read_number(&p), ny = read_number(&p);
            if (relative) {
                x1 += x;
                y1 += y;
                x2 += x;
                y2 += y;
                nx += x;
                ny += y;
            }
            cairo_curve_to(cr, x1, y1, x2, y2, nx, ny);
            last_cx = x2;
            last_cy = y2;
            cubic = true;
            x = nx;
            y = ny;
        } else if (upper == 'S') {
            double x2 = read_number(&p), y2 = read_number(&p);
            double nx = read_number(&p), ny = read_number(&p);
            if (relative) {
                x2 += x;
                y2 += y;
                nx += x;
                ny += y;
            }
            double x1 = cubic ? 2 * x - last_cx : x;
            double y1 = cubic ? 2 * y - last_cy : y;
            cairo_curve_to(cr, x1, y1, x2, y2, nx, ny);
            last_cx = x2;
            last_cy = y2;
            cubic = true;
            x = nx;
            y = ny;
        } else if (upper == 'A') {
            double rx = read_number(&p), ry = read_number(&p);
            double rotation = read_number(&p);
            bool large = read_number(&p) != 0;
            bool sweep = read_number(&p) != 0;
            double nx = read_number(&p), ny = read_number(&p);
            if (relative) {
                nx += x;
                ny += y;
            }
            svg_arc(cr, rx, ry, rotation, large, sweep, x, y, nx, ny);
            cubic = false;
            x = nx;
            y = ny;
        } else {
            break;
        }
    }
}

static void icon_draw(cairo_t *cr, enum cap_icon icon, double x, double y, double size, double gray, double opacity)
{
    if (icon < 0 || icon >= ICON_COUNT || size <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / 24.0, size / 24.0);
    cairo_set_line_width(cr, 2.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, gray, gray, gray, opacity);
    for (int i = 0; i < 7 && icon_paths[icon][i]; i++) {
        cairo_new_sub_path(cr);
        svg_path(cr, icon_paths[icon][i]);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static int layout(const struct capture_panel *self, double width, struct button *items)
{
    int i = 0;
    items[i++] = (struct button){MODE_SHOT, ICON_CAMERA, 19, 32};
    items[i++] = (struct button){MODE_VIDEO, ICON_VIDEO, 53, 32};
    if (self->video) {
        items[i++] = (struct button){CAP_REGION, ICON_SCAN, 98, 30};
        items[i++] = (struct button){CAP_RECORD, ICON_MONITOR, 129, 30};
        items[i++] = (struct button){AUDIO, self->service.audio ? ICON_SOUND : ICON_MUTED, 160, 30};
    } else {
        items[i++] = (struct button){CAP_RECT, ICON_SCAN, 98, 30};
        items[i++] = (struct button){CAP_FREE, ICON_LASSO, 129, 30};
        items[i++] = (struct button){CAP_WINDOW, ICON_WINDOW, 160, 30};
        items[i++] = (struct button){CAP_FULL, ICON_MONITOR, 191, 30};
    }
    items[i++] = (struct button){CAP_OCR, ICON_OCR, width - 111, 30};
    items[i++] = (struct button){CAP_PICKER, ICON_PICKER, width - 80, 30};
    items[i++] = (struct button){CLOSE, ICON_CLOSE, width - 40, 24};
    return i;
}

static bool available(const struct capture_panel *self, int id)
{
    if (id == AUDIO) return self->service.can_audio;
    return id >= CAP_ACTIONS || self->service.available[id];
}

static void tick(uint64_t, void *data)
{
    struct capture_panel *self = data;
    self->changed(self->data);
}

static void complete(void *data)
{
    struct capture_panel *self = data;
    if (self->service.recorder) {
        self->phase = CAP_RECORDING;
        timer_start(&self->tick, 40, 40);
    } else {
        self->phase = CAP_IDLE;
        timer_stop(&self->tick);
    }
    self->changed(self->data);
}

static void draw_selection(struct surface *surface, cairo_t *cr)
{
    struct capture_panel *self = surface->data;
    cairo_set_source_rgba(cr, 0, 0, 0, .35);
    cairo_paint(cr);
    GArray *points = self->service.points;
    if (!points->len) return;
    for (guint i = 0; i < points->len; i++) {
        struct capture_point p = g_array_index(points, struct capture_point, i);
        cairo_line_to(cr, p.x, p.y);
    }
    cairo_close_path(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_fill_preserve(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
}

static void start_selection(struct capture_panel *self)
{
    self->phase = CAP_SELECT;
    self->drawing = false;
    g_array_set_size(self->service.points, 0);
    struct surface *surface = &self->selection;
    surface_init(surface, self->wayland, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
    surface_set_listener(surface, NULL, draw_selection, self);
    surface_set_size(surface, 0, 0);
    surface_set_anchor(surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                                    ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    surface_set_exclusive_zone(surface, -1);
    surface_set_keyboard(surface, KEYBOARD_EXCLUSIVE);
    wl_surface_commit(surface->wl_surface);
}

void capture_init(struct capture_panel *self, struct event *event, struct wayland *wayland, void (*changed)(void *),
                  void *data)
{
    *self = (struct capture_panel){.wayland = wayland,
                                   .changed = changed,
                                   .data = data,
                                   .style = {.width = SHOT_WIDTH, .height = HEIGHT, .radius = 16}};
    capture_service_init(&self->service, event, complete, self);
    timer_init(&self->tick, event, tick, self);
}

void capture_update(struct capture_panel *self, uint32_t time)
{
    if (self->phase == CAP_READY) {
        if (self->action == CAP_FREE && !self->drawing)
            start_selection(self);
        else {
            self->phase = CAP_WORKING;
            capture_service_update(&self->service, self->action);
        }
    }
    if (!animation_get_running(&self->motion)) return;
    animation_update(&self->motion, time);
    self->style.width = animation_lerp(&self->motion, self->from, self->target);
}

void capture_destroy(struct capture_panel *self)
{
    if (self->phase == CAP_SELECT) surface_destroy(&self->selection);
    capture_service_destroy(&self->service);
    timer_destroy(&self->tick);
    *self = (struct capture_panel){0};
}

const struct component_style *capture_get_style(const struct capture_panel *self)
{
    return &self->style;
}
const struct component_style *capture_get_record_style(void)
{
    return &record_style;
}
const struct component_style *capture_get_notice_style(void)
{
    return &notice_style;
}

int capture_hit(const struct capture_panel *self, double width, double x, double y)
{
    if (self->phase == CAP_RECORDING) return STOP + 1;
    if (self->phase != CAP_IDLE || width < VIDEO_WIDTH) return 0;
    struct button items[9];
    int count = layout(self, width, items);
    for (int i = 0; i < count; i++) {
        struct button b = items[i];
        if (x >= b.x && x < b.x + b.size && fabs(y - HEIGHT / 2) <= b.size / 2 && available(self, b.id))
            return b.id + 1;
    }
    return 0;
}

bool capture_activate(struct capture_panel *self, int hit)
{
    if (!hit) return false;
    int id = hit - 1;
    if (id == CLOSE) return true;
    if (id == STOP)
        capture_service_stop(&self->service);
    else if (id == AUDIO)
        self->service.audio = !self->service.audio;
    else if (id == MODE_SHOT || id == MODE_VIDEO) {
        self->video = id == MODE_VIDEO;
        self->from = self->style.width;
        self->target = self->video ? VIDEO_WIDTH : SHOT_WIDTH;
        animation_init(&self->motion, 200);
    } else {
        self->action = id;
        self->drawing = false;
        self->phase = CAP_HIDE;
    }
    return false;
}

void capture_drag(struct capture_panel *self, double x, double y)
{
    if (!self->drawing) return;
    struct capture_point p = {x, y};
    g_array_append_val(self->service.points, p);
    surface_update(&self->selection);
}

void capture_cancel(struct capture_panel *self)
{
    surface_destroy(&self->selection);
    self->service.notice[0] = 0;
    complete(self);
}

void capture_select(struct capture_panel *self, double x, double y, bool pressed)
{
    if (pressed) {
        self->drawing = true;
        capture_drag(self, x, y);
    } else if (self->drawing) {
        if (self->service.points->len < 3) {
            capture_cancel(self);
            return;
        }
        self->service.width = self->selection.width;
        self->service.height = self->selection.height;
        surface_destroy(&self->selection);
        self->phase = CAP_HIDE;
        self->changed(self->data);
    }
}

static void fill(cairo_t *cr, double x, double y, double width, double height, double radius, int gray)
{
    draw_rounded_rect(cr, x, y, width, height, radius);
    cairo_set_source_rgb(cr, gray / 255., gray / 255., gray / 255.);
    cairo_fill(cr);
}

void capture_draw(const struct capture_panel *self, cairo_t *cr, double width)
{
    if (width < VIDEO_WIDTH) return;
    fill(cr, 16, 8, 72, 38, 9, 0x1c);
    fill(cr, 95, 9, width - 216, 36, 9, 0x19);
    fill(cr, width - 114, 9, 67, 36, 9, 0x19);
    struct button items[9];
    int count = layout(self, width, items);
    for (int i = 0; i < count; i++) {
        struct button b = items[i];
        bool enabled = available(self, b.id);
        bool mode = b.id == MODE_SHOT || b.id == MODE_VIDEO;
        bool selected = b.id == (self->video ? MODE_VIDEO : MODE_SHOT);
        bool area = b.id == CAP_RECT || b.id == CAP_REGION;
        if (selected || area) fill(cr, b.x, (HEIGHT - b.size) / 2, b.size, b.size, 6, selected ? 0x44 : 0x36);
        int gray = mode ? (selected ? 0xdd : 0x77) : (b.id == CLOSE || !enabled ? 0x88 : 0xcc);
        int size = b.id == CLOSE ? 16 : 20;
        icon_draw(cr, b.icon, b.x + (b.size - size) / 2, (HEIGHT - size) / 2., size, gray / 255., enabled ? 1 : .4);
    }
}

void capture_draw_record(const struct capture_panel *self, cairo_t *cr)
{
    double elapsed = (g_get_monotonic_time() - self->service.started) / (double)G_USEC_PER_SEC;
    int seconds = elapsed;
    double opacity = 0.65 + 0.35 * cos(M_PI * elapsed);
    char label[24];
    snprintf(label, sizeof(label), "%02d:%02d", seconds / 60, seconds % 60);
    cairo_new_path(cr);
    cairo_arc(cr, 26, 17, 4, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, .94, .267, .267, opacity);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, .867, .867, .867);
    draw_label(cr, label, "Inter Bold 12px", 40, 0, 58, 34, PANGO_ALIGN_LEFT);
}

void capture_draw_notice(const struct capture_panel *self, cairo_t *cr, double width)
{
    const struct capture_service *service = &self->service;
    if (service->error)
        cairo_set_source_rgb(cr, .94, .267, .267);
    else
        cairo_set_source_rgb(cr, .8, .8, .8);
    draw_label(cr, service->notice, "Inter Bold 14px", 10, 0, width - 20, 34, PANGO_ALIGN_CENTER);
}
