#include "launcher.h"
#include "core/draw.h"

#include <math.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static const struct component_style style = {.width = 400, .height = 300, .radius = 22};
static const char font[] = "Inter Bold 15px";
static const char calculator_font[] = "Inter Bold 13px";
static const double foreground = 0xdd / 255.0;
enum
{
    padding = 12,
    search_height = 36,
    top = padding + search_height + 4,
    row_height = 46,
    gap = 2,
    stride = row_height + gap,
    icon_size = 28,
    icon_x = padding + 11,
    title_x = icon_x + icon_size + 12,
    calculator_height = 90,
    calculator_result_height = 130,
    calculator_top = padding + search_height + 6,
    calculator_input_limit = 512,
};

static int result_count(const struct launcher_panel *self)
{
    if (self->mode == LAUNCHER_CLIPBOARD) return self->clipboard.entries ? self->clipboard.entries->len : 0;
    if (self->mode == LAUNCHER_COMMANDS) return self->command_count;
    if (self->mode == LAUNCHER_CALCULATOR) return 0;
    return applications_get_count(&self->apps);
}

static void reset_selection(struct launcher_panel *self)
{
    self->failed = false;
    self->selected = 0;
    self->scroll = self->position = 0;
    animation_destroy(&self->selection);
}

static void resize_to(struct launcher_panel *self, double height)
{
    if (height == self->height_target) return;
    self->height_from = self->height;
    self->height_target = height;
    animation_init(&self->resize, 350);
}

static int calculator_target_height(const struct launcher_panel *self)
{
    return self->calculation == CALCULATOR_OK ? calculator_result_height : calculator_height;
}

static void filter(struct launcher_panel *self)
{
    self->mode = self->query->str[0] == '>' ? LAUNCHER_COMMANDS : LAUNCHER_APPS;
    if (self->mode == LAUNCHER_COMMANDS) {
        g_autofree char *needle = g_utf8_casefold(self->query->str + 1, -1);
        g_strstrip(needle);
        self->command_count = 0;
        if (strstr("clipboard", needle)) self->commands[self->command_count++] = LAUNCHER_CLIPBOARD;
        if (strstr("calculator", needle)) self->commands[self->command_count++] = LAUNCHER_CALCULATOR;
    } else {
        applications_search(&self->apps, self->query->str);
    }
    reset_selection(self);
    resize_to(self, style.height);
}

static bool choose(struct launcher_panel *self, int index, bool reveal)
{
    if (index < 0 || index >= result_count(self)) return false;
    if (reveal) {
        double y = index * stride;
        double visible = style.height - top - padding;
        self->scroll = CLAMP(self->scroll, y + row_height - visible, y);
    }
    if (index == self->selected) return false;
    self->failed = false;
    self->selected = index;
    self->from = self->position;
    animation_init(&self->selection, 140);
    return true;
}

void launcher_init(struct launcher_panel *self, struct event *event, void (*changed)(void *, bool), void *data)
{
    *self = (struct launcher_panel){.query = g_string_new(NULL), .expression = g_string_new(NULL),
                                    .height = style.height, .height_target = style.height};
    applications_init(&self->apps);
    clipboard_init(&self->clipboard, event, changed, data);
}

void launcher_update(struct launcher_panel *self, uint32_t time)
{
    if (animation_get_running(&self->selection)) {
        animation_update(&self->selection, time);
        self->position = animation_lerp(&self->selection, self->from, self->selected);
    }
    if (animation_get_running(&self->resize)) {
        animation_update(&self->resize, time);
        self->height = animation_lerp(&self->resize, self->height_from, self->height_target);
    }
}

void launcher_destroy(struct launcher_panel *self)
{
    clipboard_destroy(&self->clipboard);
    applications_destroy(&self->apps);
    g_string_free(self->query, TRUE);
    g_string_free(self->expression, TRUE);
    *self = (struct launcher_panel){0};
}

const struct component_style *launcher_get_style(void)
{
    return &style;
}

void launcher_open(struct launcher_panel *self)
{
    applications_update(&self->apps);
    g_string_truncate(self->query, 0);
    self->caret = 0;
    self->height = self->height_target = style.height;
    animation_destroy(&self->resize);
    filter(self);
}

void launcher_close(struct launcher_panel *self)
{
    if (self->mode == LAUNCHER_CLIPBOARD || self->mode == LAUNCHER_CALCULATOR)
        clipboard_close(&self->clipboard);
}

int launcher_hit(const struct launcher_panel *self, double width, double height, double x, double y)
{
    if (x < padding || x >= width - padding || y < top || y >= height - padding) return 0;
    if (self->mode == LAUNCHER_CALCULATOR)
        return self->calculation == CALCULATOR_OK && y >= calculator_top && y < calculator_result_height - padding;
    double offset = y - top + self->scroll;
    int index = offset / stride;
    if (fmod(offset, stride) >= row_height || index >= result_count(self)) return 0;
    return index + 1;
}

bool launcher_hover(struct launcher_panel *self, int hit)
{
    return choose(self, hit - 1, false);
}

bool launcher_activate(struct launcher_panel *self, int hit)
{
    if (self->mode == LAUNCHER_CALCULATOR) {
        if (hit == 1 && self->calculation == CALCULATOR_OK) clipboard_copy_text(&self->clipboard, self->result);
        return false;
    }
    if (hit < 1 || hit > result_count(self)) return false;
    choose(self, hit - 1, false);
    if (self->mode == LAUNCHER_COMMANDS) {
        self->mode = self->commands[hit - 1];
        reset_selection(self);
        if (self->mode == LAUNCHER_CLIPBOARD) {
            clipboard_open(&self->clipboard);
        } else {
            g_string_truncate(self->expression, 0);
            self->expression_caret = 0;
            self->calculation = CALCULATOR_INCOMPLETE;
            resize_to(self, calculator_height);
        }
        return false;
    }
    if (self->mode == LAUNCHER_CLIPBOARD) {
        clipboard_copy(&self->clipboard, hit - 1);
        return false;
    }
    self->failed = !applications_launch(&self->apps, hit - 1);
    return !self->failed;
}

void launcher_scroll(struct launcher_panel *self, double delta, bool discrete)
{
    double total = result_count(self) * stride - gap;
    double visible = style.height - top - padding;
    self->scroll = CLAMP(self->scroll + delta * stride / (discrete ? 1 : 15), 0, fmax(0, total - visible));
}

// Return true for content changes; caret-only moves still redraw the panel.
static bool edit_input(GString *input, int *caret, uint32_t sym, const char *text, size_t limit)
{
    char *cursor = input->str + *caret;
    int prev = *caret ? g_utf8_prev_char(cursor) - input->str : 0;
    int next = *cursor ? g_utf8_next_char(cursor) - input->str : *caret;
    switch (sym) {
    case XKB_KEY_Left:
        *caret = prev;
        return false;
    case XKB_KEY_Right:
        *caret = next;
        return false;
    case XKB_KEY_Home:
        *caret = 0;
        return false;
    case XKB_KEY_End:
        *caret = input->len;
        return false;
    case XKB_KEY_BackSpace:
        if (!*caret) return false;
        g_string_erase(input, prev, *caret - prev);
        *caret = prev;
        return true;
    case XKB_KEY_Delete:
        if (!*cursor) return false;
        g_string_erase(input, *caret, next - *caret);
        return true;
    default:
        if (*text == '\x15') { // Ctrl-U
            g_string_truncate(input, 0);
            *caret = 0;
            return true;
        }
        if (!*text || !g_unichar_isprint(g_utf8_get_char(text))) return false;
        size_t len = strlen(text);
        if (input->len + len > limit) return false;
        g_string_insert_len(input, *caret, text, len);
        *caret += len;
        return true;
    }
}

bool launcher_key(struct launcher_panel *self, uint32_t sym, const char *text)
{
    if (*text == '\x10') sym = XKB_KEY_Up;   // Ctrl-P
    if (*text == '\x0e') sym = XKB_KEY_Down; // Ctrl-N
    if (self->mode == LAUNCHER_CLIPBOARD) {
        switch (sym) {
        case XKB_KEY_Escape:
            clipboard_close(&self->clipboard);
            filter(self);
            break;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
            launcher_activate(self, self->selected + 1);
            break;
        case XKB_KEY_k:
        case XKB_KEY_Up:
            choose(self, self->selected - 1, true);
            break;
        case XKB_KEY_j:
        case XKB_KEY_Down:
            choose(self, self->selected + 1, true);
            break;
        }
        return false;
    }
    if (self->mode == LAUNCHER_CALCULATOR) {
        if (sym == XKB_KEY_Escape) {
            clipboard_close(&self->clipboard);
            filter(self);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
            launcher_activate(self, 1);
        } else if (edit_input(self->expression, &self->expression_caret, sym, text, calculator_input_limit)) {
            if (!self->clipboard.job.thread) self->clipboard.status = NULL;
            double value;
            self->calculation = calculator_eval(self->expression->str, &value);
            if (self->calculation == CALCULATOR_OK) calculator_format(value, 12, self->result, sizeof(self->result));
            resize_to(self, calculator_target_height(self));
        }
        return false;
    }
    switch (sym) {
    case XKB_KEY_Escape:
        return true;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        return launcher_activate(self, self->selected + 1);
    case XKB_KEY_Up:
    case XKB_KEY_Down:
        choose(self, self->selected + (sym == XKB_KEY_Up ? -1 : 1), true);
        return false;
    default:
        if (edit_input(self->query, &self->caret, sym, text, 256)) filter(self);
        return false;
    }
}

static void draw_calculator_icon(cairo_t *cr, double x, double y, double size);

static void draw_search(const struct launcher_panel *self, cairo_t *cr, double width)
{
    bool calculator = self->mode == LAUNCHER_CALCULATOR;
    const GString *input = calculator ? self->expression : self->query;
    int offset = calculator ? self->expression_caret : self->caret;
    const double center = padding + search_height / 2, cx = padding + 7 + 14 * .42, cy = center - 1.4, r = 14 * .29;
    cairo_set_source_rgb(cr, .533, .533, .533);
    cairo_set_line_width(cr, 1.4);
    cairo_new_path(cr);
    if (self->mode == LAUNCHER_COMMANDS) {
        cairo_move_to(cr, cx - 3, center - 4);
        cairo_line_to(cr, cx + 2, center);
        cairo_line_to(cr, cx - 3, center + 4);
    } else if (calculator) {
        draw_calculator_icon(cr, padding + 6, center - 7, 14);
    } else {
        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
        cairo_move_to(cr, cx + r * .70, cy + r * .70);
        cairo_line_to(cr, cx + r * 1.65, cy + r * 1.65);
    }
    cairo_stroke(cr);
    double status = self->failed ? fmin(100, width * .32) : 0;
    if (self->failed)
        draw_label(cr, "Launch failed", font, width - padding - status, padding, status, search_height,
                   PANGO_ALIGN_RIGHT);
    double start = padding + 30, available = width - padding - start - 5 - status;
    if (available <= 0) return;
    bool empty = !input->len;
    PangoLayout *line = draw_text_layout(cr, empty ? (calculator ? "Calculate…" : "Search...") : input->str,
                                         calculator ? calculator_font : font);
    PangoRectangle logical, cursor;
    pango_layout_get_pixel_extents(line, NULL, &logical);
    pango_layout_get_cursor_pos(line, offset, &cursor, NULL);
    double caret = (double)cursor.x / PANGO_SCALE;
    double x = start - fmax(0, caret - available + 2);
    cairo_save(cr);
    cairo_rectangle(cr, start - 2, padding, available + 2, search_height);
    cairo_clip(cr);
    if (!empty) cairo_set_source_rgb(cr, foreground, foreground, foreground);
    cairo_move_to(cr, x, center - logical.height / 2.0 - logical.y);
    pango_cairo_show_layout(cr, line);
    if (!empty) {
        double half = calculator ? logical.height * .38 : 8;
        cairo_rectangle(cr, x + caret, center - half, 1, half * 2);
        if (calculator) cairo_set_source_rgb(cr, .533, .533, .533);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    g_object_unref(line);
    if (calculator) {
        cairo_set_source_rgb(cr, .098, .098, .098);
        cairo_rectangle(cr, padding, padding + search_height, width - 2 * padding, 1);
        cairo_fill(cr);
    }
}

static void draw_icon(struct launcher_panel *self, cairo_t *cr, int index, double y)
{
    double scale = 1, dy = 0;
    cairo_user_to_device_distance(cr, &scale, &dy);
    cairo_surface_t *icon = applications_get_icon(&self->apps, index, ceil(icon_size * scale));
    if (icon) {
        double w = cairo_image_surface_get_width(icon), h = cairo_image_surface_get_height(icon);
        double factor = icon_size / fmax(w, h);
        cairo_save(cr);
        cairo_translate(cr, icon_x + (icon_size - w * factor) / 2, y + (icon_size - h * factor) / 2);
        cairo_scale(cr, factor, factor);
        cairo_set_source_surface(cr, icon, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_set_source_rgba(cr, foreground, foreground, foreground, .45);
        for (int i = 0; i < 4; i++) {
            draw_rounded_rect(cr, icon_x + 6 + i % 2 * 9, y + 6 + i / 2 * 9, 6.5, 6.5, 1.4);
            cairo_fill(cr);
        }
    }
}

static void draw_clipboard_icon(cairo_t *cr, double x, double y)
{
    cairo_set_source_rgb(cr, foreground, foreground, foreground);
    cairo_set_line_width(cr, 1.5);
    draw_rounded_rect(cr, x + 6, y + 6, 16, 19, 2);
    cairo_stroke(cr);
    draw_rounded_rect(cr, x + 10, y + 3, 8, 5, 1.5);
    cairo_fill(cr);
    cairo_move_to(cr, x + 10, y + 13);
    cairo_line_to(cr, x + 18, y + 13);
    cairo_move_to(cr, x + 10, y + 18);
    cairo_line_to(cr, x + 18, y + 18);
    cairo_stroke(cr);
}

static void draw_calculator_icon(cairo_t *cr, double x, double y, double size)
{
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / 24, size / 24);
    cairo_set_line_width(cr, 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    draw_rounded_rect(cr, 5, 2, 14, 20, 2);
    cairo_stroke(cr);
    cairo_move_to(cr, 8, 7);
    cairo_line_to(cr, 16, 7);
    for (int y = 11; y <= 18; y += 3) {
        cairo_move_to(cr, 8, y);
        cairo_line_to(cr, 10, y);
        cairo_move_to(cr, 14, y);
        cairo_line_to(cr, 16, y);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void draw_calculation(const struct launcher_panel *self, cairo_t *cr, double width, double height)
{
    double inner = width - 2 * padding;
    if (inner < 60 || height < padding + search_height) return;
    draw_search(self, cr, width);
    double available = fmin(height, calculator_target_height(self)) - padding - calculator_top;
    if (available <= 0) return;
    if (self->calculation == CALCULATOR_OK) {
        draw_rounded_rect(cr, padding, calculator_top, inner, available, fmin(6, available / 2));
        cairo_set_source_rgb(cr, .1255, .1255, .1255);
        cairo_fill(cr);

        char preview[calculator_input_limit + 3];
        g_snprintf(preview, sizeof(preview), "%s =", self->expression->str);
        double preview_height = fmin(available * .4, 23);
        const char *message = self->clipboard.status ? self->clipboard.status : preview;
        cairo_set_source_rgba(cr, foreground, foreground, foreground, .62);
        draw_label(cr, message, calculator_font, padding + 10, calculator_top, inner - 20, preview_height,
                   PANGO_ALIGN_LEFT);
        cairo_set_source_rgb(cr, foreground, foreground, foreground);
        draw_label(cr, self->result, "Inter Bold 24px", padding + 10, calculator_top + preview_height, inner - 20,
                   available - preview_height, PANGO_ALIGN_LEFT);
        return;
    }
    const char *message = NULL;
    switch (self->calculation) {
    case CALCULATOR_SYNTAX_ERROR: message = "Invalid expression"; break;
    case CALCULATOR_DIVISION_BY_ZERO: message = "Division by zero"; break;
    case CALCULATOR_DOMAIN_ERROR: message = "Outside the function domain"; break;
    case CALCULATOR_OVERFLOW: message = "Number out of range"; break;
    case CALCULATOR_LIMIT_EXCEEDED: message = "Expression too complex"; break;
    case CALCULATOR_INCOMPLETE:
    case CALCULATOR_OK: break;
    }
    if (message) {
        cairo_set_source_rgba(cr, foreground, foreground, foreground, .6);
        draw_label(cr, message, calculator_font, padding + 8, calculator_top, inner - 16, available,
                   PANGO_ALIGN_LEFT);
    }
}

static void draw_thumbnail(cairo_t *cr, cairo_surface_t *image, double x, double y, double w, double h)
{
    cairo_save(cr);
    draw_rounded_rect(cr, x, y, w, h, 4);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, .08);
    cairo_paint(cr);
    if (image) {
        int iw = cairo_image_surface_get_width(image), ih = cairo_image_surface_get_height(image);
        double scale = fmin(w / iw, h / ih);
        cairo_translate(cr, x + (w - iw * scale) / 2, y + (h - ih * scale) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, image, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_rectangle(cr, 0, 0, iw, ih);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

void launcher_draw(struct launcher_panel *self, cairo_t *cr, double width, double height)
{
    if (self->mode == LAUNCHER_CALCULATOR) {
        draw_calculation(self, cr, width, height);
        return;
    }
    double inner = width - 2 * padding, visible = height - top - padding;
    if (inner < 40 || visible <= 0) return;
    int count = result_count(self);
    if (self->mode == LAUNCHER_CLIPBOARD) {
        cairo_set_source_rgb(cr, foreground, foreground, foreground);
        draw_label(cr, "Clipboard", font, padding + 8, padding, inner / 3, search_height, PANGO_ALIGN_LEFT);
        if (count && self->clipboard.status) {
            cairo_set_source_rgba(cr, foreground, foreground, foreground, .6);
            draw_label(cr, self->clipboard.status, "Inter 12px", padding + inner / 3, padding, 2 * inner / 3 - 8,
                       search_height, PANGO_ALIGN_RIGHT);
        }
    } else {
        draw_search(self, cr, width);
    }
    if (!count) {
        const char *message = self->mode == LAUNCHER_CLIPBOARD ? self->clipboard.status :
                              self->mode == LAUNCHER_COMMANDS ? "No matching commands" :
                              self->query->len ? "No matching applications" : "No applications";
        cairo_set_source_rgba(cr, foreground, foreground, foreground, .5);
        if (message)
            draw_label(cr, message, font, padding, top + 4, inner, fmin(visible, 32), PANGO_ALIGN_CENTER);
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, padding, top, inner, visible);
    cairo_clip(cr);
    double selected_y = top + self->position * stride - self->scroll;
    draw_rounded_rect(cr, padding, selected_y, inner, row_height, 6);
    cairo_set_source_rgb(cr, .1255, .1255, .1255);
    cairo_fill(cr);
    draw_rounded_rect(cr, padding + 1, selected_y + (row_height - 24) / 2, 2, 24, 1);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
    double y = top - fmod(self->scroll, stride);
    for (int i = self->scroll / stride; i < count && y < top + visible; i++, y += stride) {
        const char *name;
        double left = title_x, icon_y = y + (row_height - icon_size) / 2;
        if (self->mode == LAUNCHER_APPS) {
            draw_icon(self, cr, i, icon_y);
            name = applications_get_name(&self->apps, i);
        } else if (self->mode == LAUNCHER_COMMANDS) {
            if (self->commands[i] == LAUNCHER_CALCULATOR) {
                cairo_set_source_rgb(cr, foreground, foreground, foreground);
                draw_calculator_icon(cr, icon_x, icon_y, icon_size);
                name = "Calculator";
            } else {
                draw_clipboard_icon(cr, icon_x, icon_y);
                name = "Clipboard";
            }
        } else {
            left = padding + 14;
            if (clipboard_is_image(&self->clipboard, i)) {
                cairo_surface_t *thumbnail = clipboard_thumbnail(&self->clipboard, i);
                draw_thumbnail(cr, thumbnail, left, y + 5, 64, row_height - 10);
                left += 74;
                name = "Image";
            } else {
                name = clipboard_preview(&self->clipboard, i);
            }
        }
        cairo_set_source_rgba(cr, foreground, foreground, foreground, i == self->selected ? 1 : .65);
        draw_label(cr, name, font, left, y, width - padding - left - 8, row_height, PANGO_ALIGN_LEFT);
    }
    cairo_restore(cr);
}
