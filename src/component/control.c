#include "control.h"
#include "core/draw.h"
#include "service/audio.h"
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static const struct component_style style = {.width = 400, .height = 366, .max_height = 366, .radius = 22};
enum
{
    PADDING = 14,
    CARD_HEIGHT = 76,
    CARD_RADIUS = 12,
    CARD_GAP = 8
};
enum
{
    EDIT_NONE,
    EDIT_WIFI,
    EDIT_PIN,
    EDIT_PASSKEY
};
enum icon
{
    ICON_WIFI,
    ICON_BT,
    ICON_LOCK,
    ICON_CHECK,
    ICON_DOWN,
    ICON_UP,
    ICON_AUDIO,
    ICON_INPUT,
    ICON_PHONE,
    ICON_BATTERY,
    ICON_CPU,
    ICON_DRIVE,
    ICON_VOLUME,
    ICON_MUTED
};
enum text_role
{
    TEXT_TIME,
    TEXT_CARD,
    TEXT_SECTION,
    TEXT_ROW,
    TEXT_SECONDARY,
    TEXT_BATTERY
};
enum
{
    SECTION_GAP = 10,
    CARD_PADDING = 12,
    CARD_ICON = 18,
    DETAIL_PADDING = 10,
    ROW_GAP = 3,
    HEADER_HEIGHT = 24,
    HEADER_CENTER = 21,
    CARD_TOP = 44,
    DETAIL_HEADER_HEIGHT = 20,
    HANDLE_WIDTH = 32,
    HANDLE_HEIGHT = 3,
    HANDLE_BOTTOM = 14,
    VOLUME_HEIGHT = 36,
    ROW_HEIGHT = 32,
    ROW_CONNECTED_HEIGHT = 42,
    PROMPT_HEIGHT = 59,
    PROMPT_STEP = 63,
    ACTION_HEIGHT = 25,
    STATUS_HEIGHT = 16,
    SWITCH_WIDTH = 30,
    SWITCH_HEIGHT = 17,
    SWITCH_KNOB = 13,
    DETAIL_HEAD = 36,
    CPU_GRAPH_TOP = 74,
    CPU_GRAPH_HEIGHT = 54,
    DRIVE_RING_CENTER = 92,
    DRIVE_RING_RADIUS = 30,
    DRIVE_RING_STROKE = 6
};

static const BluetoothDevice *find_device(const BluetoothService *bt, const char *path);
static const char *detail_status(const ControlPanel *panel, enum control_section section);
static double detail_span(const ControlPanel *panel, enum control_section section, unsigned rows);
static bool bt_prompt_active(const ControlPanel *panel, enum control_section section);

static void animate(struct control_value *value, double target)
{
    if (target == value->target) return;
    value->target = target;
    value->from = value->value;
    animation_init(&value->motion, 350);
}

static void advance(struct control_value *value, uint32_t time)
{
    if (!animation_get_running(&value->motion)) return;
    animation_update(&value->motion, time);
    value->value = animation_lerp(&value->motion, value->from, value->target);
}

static void control_time(ControlPanel *panel)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(panel->time, sizeof(panel->time), "%I:%M %p", &local);
    strftime(panel->date, sizeof(panel->date), "%a, %b %d", &local);
}

static void clear_input(ControlPanel *panel)
{
    explicit_bzero(panel->input, sizeof(panel->input));
    panel->caret = 0;
}

static void control_sync_input(ControlPanel *panel)
{
    int kind = EDIT_NONE;
    if (panel->visible && panel->section == CONTROL_WIFI && panel->services->network.operation == WIFI_PASSWORD)
        kind = EDIT_WIFI;
    if (panel->visible && panel->section == CONTROL_BLUETOOTH) {
        enum bluetooth_auth auth = panel->services->bluetooth.auth;
        if (auth == BT_AUTH_PIN) kind = EDIT_PIN;
        if (auth == BT_AUTH_PASSKEY) kind = EDIT_PASSKEY;
    }
    uint64_t serial = kind == EDIT_PIN || kind == EDIT_PASSKEY ? panel->services->bluetooth.auth_serial : 0;
    if (kind != panel->input_kind || serial != panel->input_serial) {
        clear_input(panel);
        panel->input_kind = kind;
        panel->input_serial = serial;
        panel->reveal_input = kind == EDIT_WIFI;
    }
}

static void scan_if_ready(ControlPanel *panel)
{
    const WifiState *state = &panel->services->network.state;
    bool ready = panel->visible && panel->section == CONTROL_WIFI && state->ready && state->enabled &&
                 state->hardware && *state->device;
    bool scan = ready && !panel->wifi_scan_ready;
    panel->wifi_scan_ready = ready;
    if (scan) network_scan(&panel->services->network);
}

static void service_changed(void *data, enum system_change event)
{
    ControlPanel *panel = data;
    if (!panel->visible) return;
    if (event != EVENT_BATTERY_CHANGED) {
        panel->hit_count = 0;
        panel->hover = -1;
        panel->editor = panel->submit = panel->cancel = (PanelRect){0};
    }
    if (event == EVENT_NETWORK_CHANGED) scan_if_ready(panel);
    if (event == EVENT_BLUETOOTH_CHANGED && *panel->forget) {
        GArray *devices = panel->services->bluetooth.devices;
        bool found = false;
        for (unsigned i = 0; devices && i < devices->len; i++) {
            const BluetoothDevice *device = &g_array_index(devices, BluetoothDevice, i);
            if (device->paired && !strcmp(device->path, panel->forget)) {
                found = true;
                break;
            }
        }
        if (!found) panel->forget[0] = '\0';
    }
    control_sync(panel);
    panel->changed(panel->data);
}

static void stop_interaction(ControlPanel *panel)
{
    panel->forget[0] = '\0';
    panel->input_kind = EDIT_NONE;
    panel->reveal_input = false;
    clear_input(panel);
    network_cancel_input(&panel->services->network);
    bluetooth_cancel_pairing(&panel->services->bluetooth);
}

static void set_section(ControlPanel *panel, enum control_section section)
{
    if (section == panel->section) return;
    panel->previous_section = panel->section;
    panel->section = section;
    panel->hover = -1;
    // NM sorts the real active AP first. A fresh expansion must not reopen below it.
    if (section == CONTROL_WIFI) panel->scroll[0] = 0;
    panel->hit_count = 0;
    panel->viewport = panel->editor = panel->submit = panel->cancel = (PanelRect){0};
    stop_interaction(panel);
    bluetooth_discovery(&panel->services->bluetooth, section == CONTROL_BLUETOOTH && panel->visible, false);
    scan_if_ready(panel);
    animation_init(&panel->transition, 200);
}

static void monitor_changed(void *data)
{
    ControlPanel *panel = data;
    if (!panel->visible) return;
    animate(&panel->drive, panel->monitor.drive_usage);
    panel->changed(panel->data);
}

void control_init(ControlPanel *panel, struct devices *services, void (*changed)(void *), void *data)
{
    *panel = (ControlPanel){.services = services, .style = style, .hover = -1, .changed = changed, .data = data,
                            .section = CONTROL_SYSTEM, .previous_section = CONTROL_SYSTEM};
    panel->listener = (struct device_listener){.changed = service_changed, .data = panel};
    devices_listen(services, &panel->listener);
    monitor_init(&panel->monitor, services->bus.event, monitor_changed, panel);
}

void control_update(ControlPanel *panel, uint32_t time)
{
    if (animation_get_running(&panel->transition)) animation_update(&panel->transition, time);
    advance(&panel->drive, time);
    for (int i = 0; i < 2; i++) {
        advance(&panel->switches[i], time);
        advance(&panel->cards[i], time);
    }
}

void control_destroy(ControlPanel *panel)
{
    control_set_visible(panel, false);
    devices_unlisten(panel->services, &panel->listener);
    monitor_destroy(&panel->monitor);
    *panel = (ControlPanel){0};
}

const struct component_style *control_get_style(const ControlPanel *panel)
{
    return &panel->style;
}

void control_set_visible(ControlPanel *panel, bool visible)
{
    panel->visible = visible;
    if (!visible) {
        panel->volume_dragging = false;
        set_section(panel, CONTROL_SYSTEM);
    }
    control_sync(panel);
    monitor_set_active(&panel->monitor, visible);
}

bool control_animating(const ControlPanel *panel)
{
    return panel->transition.running || panel->drive.motion.running || panel->switches[0].motion.running ||
           panel->switches[1].motion.running || panel->cards[0].motion.running || panel->cards[1].motion.running;
}

void control_sync(ControlPanel *panel)
{
    control_sync_input(panel);
    animate(&panel->switches[0], panel->services->network.state.enabled && panel->services->network.state.hardware);
    animate(&panel->switches[1], panel->services->bluetooth.powered);
    for (int i = 0; i < 2; i++) animate(&panel->cards[i], panel->section == (enum control_section)(i + 1));
}

static void set_color(cairo_t *cr, const char *color, double alpha)
{
    unsigned rgb = strtoul(color + 1, NULL, 16);
    cairo_set_source_rgba(cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255., alpha);
}

static void fill(cairo_t *cr, PanelRect rect, double radius, const char *color, double opacity)
{
    if (rect.width <= 0 || rect.height <= 0) return;
    draw_rounded_rect(cr, rect.x, rect.y, rect.width, rect.height, radius);
    set_color(cr, color, opacity);
    cairo_fill(cr);
}

static PangoLayout *text_layout(const ControlPanel *, cairo_t *cr, const char *text, enum text_role role, double)
{
    return draw_text_layout(cr, text,
                            role == TEXT_TIME   ? "Inter Medium 15px"
                            : role == TEXT_CARD ? "Inter Medium 13px"
                                                : "Inter 11px");
}

static void text_draw(const ControlPanel *, cairo_t *cr, PangoLayout *layout, PanelRect rect, double opacity,
                      const char *color, PangoAlignment alignment)
{
    if (rect.width <= 0 || rect.height <= 0) return;
    pango_layout_set_width(layout, rect.width * PANGO_SCALE);
    pango_layout_set_alignment(layout, alignment);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    int height;
    pango_layout_get_pixel_size(layout, NULL, &height);
    set_color(cr, color ? color : "#eeeeee", opacity);
    cairo_move_to(cr, rect.x, rect.y + (rect.height - height) / 2);
    pango_cairo_show_layout(cr, layout);
    // Pango leaves a current point; Cairo save/restore does not restore paths.
    cairo_new_path(cr);
}

static void label(const ControlPanel *panel, cairo_t *cr, const char *text, PanelRect rect, double opacity,
                  enum text_role role, PangoAlignment alignment)
{
    if (rect.width <= 0 || rect.height <= 0) return;
    PangoLayout *layout = text_layout(panel, cr, text, role, rect.height);
    const char *color = role == TEXT_SECONDARY ? "#888888" : role == TEXT_SECTION ? "#888888" : NULL;
    text_draw(panel, cr, layout, rect, opacity, color, alignment);
    g_object_unref(layout);
}

static void clip_box(cairo_t *cr, PanelRect rect)
{
    cairo_new_path(cr);
    cairo_rectangle(cr, rect.x, rect.y, rect.width, rect.height);
    cairo_clip(cr);
}

// Draw a 26px-wide battery, centered vertically on y.
static void battery_icon(cairo_t *cr, double x, double y, double level, bool charging,
                         const char *color, const char *level_color, double alpha)
{
    cairo_save(cr);
    cairo_new_path(cr);
    set_color(cr, color, alpha);
    cairo_set_line_width(cr, 1);
    draw_rounded_rect(cr, x + 1, y - 6, 21, 12, 3);
    cairo_stroke(cr);
    fill(cr, (PanelRect){x + 23.5, y - 2.5, 2.5, 5}, 1, color, alpha);

    double width = 17 * fmin(1, fmax(0, level / 100));
    if (width > 0)
        fill(cr, (PanelRect){x + 3, y - 4, width, 8}, fmin(1.5, width / 2), level_color, alpha);
    if (charging) {
        cairo_move_to(cr, x + 12.5, y - 4.5);
        cairo_line_to(cr, x + 8.5, y + .5);
        cairo_line_to(cr, x + 11, y + .5);
        cairo_line_to(cr, x + 10.5, y + 4.5);
        cairo_line_to(cr, x + 14.5, y - .5);
        cairo_line_to(cr, x + 12, y - .5);
        cairo_close_path(cr);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_width(cr, 1.25);
        set_color(cr, "#111111", alpha);
        cairo_stroke_preserve(cr);
        set_color(cr, "#eeeeee", alpha);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

static void icon_draw(cairo_t *cr, enum icon icon, double x, double y, double size, const char *color, double alpha,
                      unsigned strength)
{
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / 20, size / 20);
    cairo_set_line_width(cr, 1.55);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_color(cr, color, alpha);
    switch (icon) {
    case ICON_WIFI:
        for (int i = 0; i < 3; i++) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, 10, 16, 4 + i * 3.75, -2.34, -0.80);
            set_color(cr, color, strength >= (unsigned)(i * 33) ? alpha : alpha * .23);
            cairo_stroke(cr);  // Stroke each arc individually
        }
        set_color(cr, color, alpha);
        cairo_arc(cr, 10, 16, 1.1, 0, 2 * M_PI);
        cairo_fill(cr);
        break;
    case ICON_BT:
        cairo_move_to(cr, 5, 6);
        cairo_line_to(cr, 15, 13.5);
        cairo_line_to(cr, 10, 18);
        cairo_line_to(cr, 10, 2);
        cairo_line_to(cr, 15, 6.5);
        cairo_line_to(cr, 5, 14);
        break;
    case ICON_LOCK:
        draw_rounded_rect(cr, 4.5, 8.5, 11, 8, 2);
        cairo_new_sub_path(cr);
        cairo_arc(cr, 10, 8, 3.1, M_PI, 2 * M_PI);
        break;
    case ICON_CHECK:
        cairo_move_to(cr, 4, 10);
        cairo_line_to(cr, 8.5, 14);
        cairo_line_to(cr, 16, 6);
        break;
    case ICON_DOWN:
    case ICON_UP:
        cairo_set_line_width(cr, 2.5);
        cairo_move_to(cr, 3, icon == ICON_DOWN ? 7 : 13);
        cairo_line_to(cr, 10, icon == ICON_DOWN ? 13 : 7);
        cairo_line_to(cr, 17, icon == ICON_DOWN ? 7 : 13);
        break;
    case ICON_AUDIO:
        draw_rounded_rect(cr, 3, 9.5, 4, 6, 1.5);
        cairo_stroke(cr);
        cairo_new_sub_path(cr);
        cairo_move_to(cr, 7, 9.5);
        cairo_line_to(cr, 7 + 4 * sin(0.4), 9.5 - 4 * cos(0.4));
        cairo_arc(cr, 7, 14.5, 3.2, M_PI, M_PI * 1.8);
        break;
    case ICON_INPUT:
        draw_rounded_rect(cr, 2, 5, 16, 10, 2);
        cairo_move_to(cr, 6, 11.5);
        cairo_line_to(cr, 14, 11.5);
        cairo_move_to(cr, 6, 8.5);
        cairo_line_to(cr, 14, 8.5);
        break;
    case ICON_PHONE:
        draw_rounded_rect(cr, 4, 2, 10, 14, 2);
        cairo_new_sub_path(cr);
        cairo_arc(cr, 8.5, 6, 3.2, -M_PI / 3, M_PI / 3);
        break;
    case ICON_BATTERY:
        cairo_translate(cr, 1, 10);
        cairo_scale(cr, .7, .7);
        battery_icon(cr, 0, 0, strength, false, color, color, alpha);
        break;
    case ICON_CPU:
        draw_rounded_rect(cr, 4, 4, 12, 12, 2);
        draw_rounded_rect(cr, 7, 7, 6, 6, 1);
        for (int pin = 7; pin <= 13; pin += 3) {
            cairo_move_to(cr, pin, 1.5);
            cairo_line_to(cr, pin, 4);
            cairo_move_to(cr, pin, 16);
            cairo_line_to(cr, pin, 18.5);
        }
        for (int pin = 7; pin <= 13; pin += 3) {
            cairo_move_to(cr, 1.5, pin);
            cairo_line_to(cr, 4, pin);
            cairo_move_to(cr, 16, pin);
            cairo_line_to(cr, 18.5, pin);
        }
        break;
    case ICON_DRIVE:
        cairo_move_to(cr, 2.5, 10.5);
        cairo_line_to(cr, 5, 5);
        cairo_line_to(cr, 15, 5);
        cairo_line_to(cr, 17.5, 10.5);
        cairo_arc(cr, 16, 14, 1.5, 0, M_PI / 2);
        cairo_arc(cr, 4, 14, 1.5, M_PI / 2, M_PI);
        cairo_close_path(cr);
        cairo_move_to(cr, 2.5, 10.5);
        cairo_line_to(cr, 17.5, 10.5);
        cairo_move_to(cr, 13.5, 13);
        cairo_line_to(cr, 15, 13);
        break;
    case ICON_VOLUME:
    case ICON_MUTED:
        cairo_move_to(cr, 2.5, 8);
        cairo_line_to(cr, 5.5, 8);
        cairo_line_to(cr, 9, 4.5);
        cairo_line_to(cr, 9, 15.5);
        cairo_line_to(cr, 5.5, 12);
        cairo_line_to(cr, 2.5, 12);
        cairo_close_path(cr);
        if (icon == ICON_MUTED) {
            cairo_move_to(cr, 12.5, 8);
            cairo_line_to(cr, 16.5, 12);
            cairo_move_to(cr, 12.5, 12);
            cairo_line_to(cr, 16.5, 8);
        } else {
            cairo_new_sub_path(cr);
            cairo_arc(cr, 9, 10, 5, -M_PI / 4, M_PI / 4);
            cairo_new_sub_path(cr);
            cairo_arc(cr, 9, 10, 8, -M_PI / 4, M_PI / 4);
        }
        break;
    }
    cairo_stroke(cr);  // Stroke any remaining subpaths
    cairo_restore(cr);
}

static double battery_draw(ControlPanel *panel, cairo_t *cr, double right, double y, double alpha)
{
    const BatteryService *battery = &panel->services->battery;
    if (!battery->present) return 0;
    // UPower: charging, discharging, empty, fully charged, pending charge/discharge.
    bool charging = battery->state == 1;
    char percent[12];
    snprintf(percent, sizeof(percent), "%.0f%%", battery->percentage);
    double x = right - 26;
    PangoLayout *layout = text_layout(panel, cr, percent, TEXT_BATTERY, HEADER_HEIGHT);
    int width;
    pango_layout_get_pixel_size(layout, &width, NULL);
    text_draw(panel, cr, layout, (PanelRect){x - 6 - width, y - HEADER_HEIGHT / 2.0, width, HEADER_HEIGHT}, alpha,
              "#eeeeee", PANGO_ALIGN_RIGHT);
    g_object_unref(layout);

    battery_icon(cr, x, y, battery->percentage, charging, "#eeeeee", "#22c55e", alpha);
    return 26 + 6 + width;
}

static void header_draw(ControlPanel *panel, cairo_t *cr, PanelRect box, double alpha)
{
    double battery = battery_draw(panel, cr, box.x + box.width, box.y + box.height / 2, alpha);
    double available = box.width - (battery > 0 ? battery + SECTION_GAP : 0);
    const double gap = 7;
    // Tight gap between the clock and its meridiem, keeping one visual size.
    char clock[sizeof(panel->time)], meridiem[8] = "";
    g_strlcpy(clock, panel->time, sizeof(clock));
    char *separator = strrchr(clock, ' ');
    if (separator) {
        g_strlcpy(meridiem, separator + 1, sizeof(meridiem));
        char *lower = g_ascii_strdown(meridiem, -1);
        if (lower) {
            g_strlcpy(meridiem, lower, sizeof(meridiem));
            g_free(lower);
        }
        *separator = '\0';
    }
    PangoLayout *time = text_layout(panel, cr, clock, TEXT_TIME, box.height);
    PangoLayout *suffix = text_layout(panel, cr, meridiem, TEXT_TIME, box.height);
    PangoLayout *date = text_layout(panel, cr, panel->date, TEXT_SECONDARY, box.height);
    int time_width, suffix_width = 0, date_width;
    pango_layout_get_pixel_size(time, &time_width, NULL);
    pango_layout_get_pixel_size(date, &date_width, NULL);
    if (*meridiem) pango_layout_get_pixel_size(suffix, &suffix_width, NULL);
    const double meridiem_gap = 3;
    double suffix_span = suffix_width ? meridiem_gap + suffix_width : 0;
    double date_budget = fmin(date_width, available / 3);
    double clock_width = fmin(time_width, fmax(0, available - gap - date_budget - suffix_span));
    double day_width = fmin(date_width, fmax(0, available - clock_width - suffix_span - gap));
    text_draw(panel, cr, time, (PanelRect){box.x, box.y, clock_width, box.height}, alpha, NULL, PANGO_ALIGN_LEFT);
    if (suffix_width) {
        text_draw(panel, cr, suffix, (PanelRect){box.x + clock_width + meridiem_gap, box.y, suffix_width, box.height},
                  alpha, NULL, PANGO_ALIGN_LEFT);
    }
    double date_x = box.x + clock_width + suffix_span + gap;
    text_draw(panel, cr, date, (PanelRect){date_x, box.y + 1, day_width, box.height}, alpha, "#888888",
              PANGO_ALIGN_LEFT);
    g_object_unref(time);
    g_object_unref(suffix);
    g_object_unref(date);
    panel->clock = (PanelRect){box.x - 4, box.y - 4, date_x + day_width - box.x + 8, box.height + 8};
}

static const char *wifi_status(const NetworkService *network)
{
    if (!network->state.ready || !*network->state.device) return "Unavailable";
    if (!network->state.hardware) return "Hardware blocked";
    if (!network->state.enabled) return "Off";
    if (network->operation == WIFI_CONNECT || (network->state.state >= 40 && network->state.state < 100))
        return "Connecting…";
    if (network->rows && network->rows->len) {
        const WifiAccessPoint *first = &g_array_index(network->rows, WifiAccessPoint, 0);
        if (first->connected) return first->label;
    }
    return network->state.state == 100 && *network->state.active ? "Connected" : "Not connected";
}

static const char *bt_status(const BluetoothService *bluetooth, char *buffer, size_t size)
{
    if (!*bluetooth->adapter) return "Unavailable";
    if (bluetooth->devices && bluetooth->devices->len) {
        unsigned connected = 0;
        while (connected < bluetooth->devices->len &&
               g_array_index(bluetooth->devices, BluetoothDevice, connected).connected)
            connected++;
        if (connected > 1) {
            snprintf(buffer, size, "%u devices connected", connected);
            return buffer;
        }
        if (connected == 1) return g_array_index(bluetooth->devices, BluetoothDevice, 0).label;
    }
    if (!bluetooth->powered) return "Off";
    if (bluetooth->operation == BT_PAIR) return "Pairing…";
    if (bluetooth->operation == BT_CONNECT) return "Connecting…";
    return "Not connected";
}

static void card_draw(ControlPanel *panel, cairo_t *cr, PanelRect box, int index, double alpha)
{
    const NetworkService *wifi = &panel->services->network;
    const BluetoothService *bt = &panel->services->bluetooth;
    bool available = index ? *bt->adapter : wifi->state.ready && wifi->state.hardware && *wifi->state.device;
    bool pending = index ? bt->radio_pending : wifi->radio_pending;
    char count[40];
    const char *subtitle = index ? bt_status(bt, count, sizeof(count)) : wifi_status(wifi);
    if (pending) subtitle = "Updating…";
    if (panel->section != (enum control_section)(index + 1) && (index ? bt->error : wifi->error))
        subtitle = index ? bt->error : wifi->error;
    // Both collapsed cards share one background; only controls/icons mute when off.
    int gray = (int)round(25 + 23 * panel->cards[index].value);
    char background[8];
    snprintf(background, sizeof(background), "#%02x%02x%02x", gray, gray, gray);
    fill(cr, box, CARD_RADIUS, background, alpha);
    const char *color = available && (index ? bt->powered : wifi->state.enabled) ? "#eeeeee" : "#666666";
    double left = box.x + CARD_PADDING, right = box.x + box.width - CARD_PADDING;
    double icon_y = box.y + 12;
    icon_draw(cr, index ? (index && bt->powered ? ICON_BT : ICON_BATTERY) : ICON_WIFI, left, icon_y, CARD_ICON, color, alpha, 100);

    // Baselines land near 46px and 64px from the card top with these boxes.
    double label_y = box.y + 33, subtitle_y = box.y + 53;
    bool expanded = panel->section == (enum control_section)(index + 1);
    label(panel, cr, index ? "Bluetooth" : "Wi-Fi", (PanelRect){left, label_y, right - left - 18, 18}, alpha, TEXT_CARD,
          PANGO_ALIGN_LEFT);
    icon_draw(cr, expanded ? ICON_UP : ICON_DOWN, right - 10, label_y + 4, 10, "#666666", alpha, 100);
    label(panel, cr, subtitle, (PanelRect){left, subtitle_y, right - left, 15}, alpha, TEXT_SECONDARY,
          PANGO_ALIGN_LEFT);

    double fraction = panel->switches[index].value;
    int track = (int)round(68 + 170 * fraction), knob = (int)round(136 - 102 * fraction);
    char track_color[8], knob_color[8];
    snprintf(track_color, sizeof(track_color), "#%02x%02x%02x", track, track, track);
    snprintf(knob_color, sizeof(knob_color), "#%02x%02x%02x", knob, knob, knob);
    PanelRect toggle = {right - SWITCH_WIDTH, icon_y + (CARD_ICON - SWITCH_HEIGHT) / 2.0, SWITCH_WIDTH, SWITCH_HEIGHT};
    double opacity = alpha * (pending || !available ? .55 : 1);
    fill(cr, toggle, SWITCH_HEIGHT / 2.0, track_color, opacity);
    double travel = SWITCH_WIDTH - 4 - SWITCH_KNOB;
    fill(cr, (PanelRect){toggle.x + 2 + travel * fraction, toggle.y + 2, SWITCH_KNOB, SWITCH_KNOB}, SWITCH_KNOB / 2.0,
         knob_color, opacity);
    panel->card[index] = box;
    panel->toggle[index] = (PanelRect){toggle.x - 4, toggle.y - 2, toggle.width + 8, toggle.height + 4};
}

static PanelRect clip_rect(PanelRect rect, PanelRect limit)
{
    double x = fmax(rect.x, limit.x), y = fmax(rect.y, limit.y);
    return (PanelRect){x, y, fmax(0, fmin(rect.x + rect.width, limit.x + limit.width) - x),
                       fmax(0, fmin(rect.y + rect.height, limit.y + limit.height) - y)};
}

static void row_hit(ControlPanel *panel, PanelRect box, PanelRect forget, const char *path)
{
    PanelRect hit = clip_rect(box, panel->viewport);
    if (hit.height <= 0 || panel->hit_count >= G_N_ELEMENTS(panel->hits)) return;
    struct control_hit *row = &panel->hits[panel->hit_count];
    row->row = hit;
    row->forget = clip_rect(forget, panel->viewport);
    strcpy(row->path, path);
    panel->hit_count++;
}

// Geometry is shared by drawing, clipping, hit testing and scrolling.
static double wifi_row_height(const WifiAccessPoint *ap)
{
    return ap->connected ? ROW_CONNECTED_HEIGHT : ROW_HEIGHT;
}

static double bt_row_height(const BluetoothDevice *device)
{
    return device->connected ? ROW_CONNECTED_HEIGHT : ROW_HEIGHT;
}

static void row_draw(ControlPanel *panel, cairo_t *cr, PanelRect box, enum icon icon, unsigned strength,
                     const char *title, bool selected, bool connected, bool secure, bool forget, bool hovered,
                     double alpha)
{
    if (connected || selected || hovered) fill(cr, box, 7, "#202020", alpha);
    double center = box.y + box.height / 2;
    icon_draw(cr, icon, box.x + 8, center - 8, 16, connected ? "#ffffff" : "#777777", alpha, strength);
    double trailing = (connected || secure) ? 26 : 8;
    double width = box.width - 30 - trailing - (forget ? 44 : 0);
    if (connected) {
        label(panel, cr, title, (PanelRect){box.x + 30, center - 14, fmax(0, width), 16}, alpha, TEXT_ROW,
              PANGO_ALIGN_LEFT);
        label(panel, cr, "Connected", (PanelRect){box.x + 30, center + 2, fmax(0, width), 13}, alpha, TEXT_SECONDARY,
              PANGO_ALIGN_LEFT);
    } else {
        label(panel, cr, title, (PanelRect){box.x + 30, center - 8, fmax(0, width), 16}, alpha, TEXT_ROW,
              PANGO_ALIGN_LEFT);
    }
    if (forget)
        label(panel, cr, "Forget", (PanelRect){box.x + box.width - 74, center - 8, 46, 16}, alpha, TEXT_SECONDARY,
              PANGO_ALIGN_CENTER);
    if (connected || secure)
        icon_draw(cr, connected ? ICON_CHECK : ICON_LOCK, box.x + box.width - 22, center - 7, 14,
                  connected ? "#ffffff" : "#666666", alpha, 100);
}

static void button_draw(ControlPanel *panel, cairo_t *cr, PanelRect box, const char *text, double alpha)
{
    fill(cr, box, 6, "#333333", alpha);
    label(panel, cr, text, box, alpha, TEXT_ROW, PANGO_ALIGN_CENTER);
}

static void prompt_draw(ControlPanel *panel, cairo_t *cr, PanelRect box, const char *message, const char *action,
                        bool input, double alpha, enum control_section section, bool interactive)
{
    fill(cr, box, 6, "#292929", alpha);
    label(panel, cr, message, (PanelRect){box.x + 9, box.y + 2, box.width - 18, 18}, alpha, TEXT_ROW, PANGO_ALIGN_LEFT);
    double y = box.y + 24, right = box.x + box.width - 8;
    PanelRect cancel = {right - 62, y, 62, ACTION_HEIGHT}, submit = {right - 155, y, 86, ACTION_HEIGHT};
    PanelRect field = {box.x + 8, y, right - box.x - 171, ACTION_HEIGHT};
    // Bluetooth prompts sit above the scrolling viewport; Wi-Fi prompts are inline.
    PanelRect limit = section == CONTROL_BLUETOOTH ? box : panel->viewport;
    if (interactive) panel->cancel = clip_rect(cancel, limit);
    button_draw(panel, cr, cancel, "Cancel", alpha);
    if (action) {
        if (interactive) panel->submit = clip_rect(submit, limit);
        button_draw(panel, cr, submit, action, alpha);
    }
    if (input) {
        if (interactive) panel->editor = clip_rect(field, limit);
        char masked[193] = "";
        glong length = g_utf8_strlen(panel->input, -1);
        glong caret = g_utf8_pointer_to_offset(panel->input, panel->input + panel->caret);
        for (glong i = 0; i < length; i++) memcpy(masked + i * 3, "•", 3);
        fill(cr, field, 5, "#151515", alpha);
        PangoLayout *layout = draw_text_layout(cr, masked, "Inter Bold 13px");
        PangoRectangle cursor;
        pango_layout_get_cursor_pos(layout, (int)caret * 3, &cursor, NULL);
        double offset = fmax(0, (double)cursor.x / PANGO_SCALE - field.width + 14);
        cairo_save(cr);
        clip_box(cr, field);
        int height;
        pango_layout_get_pixel_size(layout, NULL, &height);
        set_color(cr, "#eeeeee", alpha);
        cairo_move_to(cr, field.x + 6 - offset, field.y + (field.height - height) / 2);
        pango_cairo_show_layout(cr, layout);
        double cursor_x = field.x + 6 - offset + (double)cursor.x / PANGO_SCALE;
        cairo_move_to(cr, cursor_x, field.y + 6);
        cairo_line_to(cr, cursor_x, field.y + field.height - 6);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        cairo_restore(cr);
        g_object_unref(layout);
    }
}

static const BluetoothDevice *find_device(const BluetoothService *bt, const char *path)
{
    if (!bt->devices || !*path) return NULL;
    for (unsigned i = 0; i < bt->devices->len; i++) {
        const BluetoothDevice *device = &g_array_index(bt->devices, BluetoothDevice, i);
        if (!strcmp(path, device->path)) return device;
    }
    return NULL;
}

static double list_height(const ControlPanel *panel, enum control_section section, unsigned count)
{
    return count ? detail_span(panel, section, count) : 0;
}

static double detail_span(const ControlPanel *panel, enum control_section section, unsigned rows)
{
    double height = 0;
    for (unsigned i = 0; i < rows; i++) {
        double row = ROW_HEIGHT;
        if (section == CONTROL_WIFI && panel->services->network.rows && i < panel->services->network.rows->len &&
            g_array_index(panel->services->network.rows, WifiAccessPoint, i).connected)
            row = ROW_CONNECTED_HEIGHT;
        if (section == CONTROL_BLUETOOTH && panel->services->bluetooth.devices &&
            i < panel->services->bluetooth.devices->len &&
            g_array_index(panel->services->bluetooth.devices, BluetoothDevice, i).connected)
            row = ROW_CONNECTED_HEIGHT;
        height += row + (i ? ROW_GAP : 0);
    }
    return height;
}

static const char *detail_status(const ControlPanel *panel, enum control_section section)
{
    const NetworkService *wifi = &panel->services->network;
    const BluetoothService *bt = &panel->services->bluetooth;
    const char *status = section == CONTROL_WIFI ? wifi->error : section == CONTROL_BLUETOOTH ? bt->error : NULL;
    if (status || section == CONTROL_SYSTEM) return status;
    if (section == CONTROL_WIFI) {
        if (wifi->operation == WIFI_LOOKUP) return "Looking for a saved profile…";
        if (wifi->operation == WIFI_CONNECT) return "Connecting…";
        if (wifi->operation == WIFI_DISCONNECT) return "Disconnecting…";
    } else {
        if (bt->operation == BT_PAIR) return "Pairing…";
        if (bt->operation == BT_CONNECT) return "Connecting…";
        if (bt->operation == BT_DISCONNECT) return "Disconnecting…";
        if (bt->operation == BT_FORGET) return "Forgetting device…";
    }
    return NULL;
}

static bool bt_prompt_active(const ControlPanel *panel, enum control_section section)
{
    const BluetoothService *bt = &panel->services->bluetooth;
    return section == CONTROL_BLUETOOTH && (find_device(bt, panel->forget) || bt->auth != BT_AUTH_NONE);
}

static void detail_draw(ControlPanel *panel, cairo_t *cr, PanelRect area, double alpha, enum control_section section,
                        bool interactive)
{
    const NetworkService *wifi = &panel->services->network;
    const BluetoothService *bt = &panel->services->bluetooth;
    bool wireless = section == CONTROL_WIFI;
    if (area.height < 40 || area.width < 120) return;
    fill(cr, area, CARD_RADIUS, "#141414", alpha);
    double left = area.x + DETAIL_PADDING, right = area.x + area.width - DETAIL_PADDING;
    double inner = right - left;
    if (inner < 40) return;

    const char *status = detail_status(panel, section);
    label(panel, cr, wireless ? "Wi-Fi Networks" : "Bluetooth Devices",
          (PanelRect){left, area.y + DETAIL_PADDING, inner, DETAIL_HEADER_HEIGHT}, alpha, TEXT_SECTION,
          PANGO_ALIGN_LEFT);

    double status_height = status ? STATUS_HEIGHT : 0;
    double top = area.y + DETAIL_HEAD + (bt_prompt_active(panel, section) ? PROMPT_STEP : 0);
    double bottom = area.y + area.height - DETAIL_PADDING - status_height;
    if (status)
        label(panel, cr, status, (PanelRect){left, bottom + 1, inner, status_height - 1}, alpha, TEXT_SECONDARY,
              PANGO_ALIGN_LEFT);

    if (bt_prompt_active(panel, section)) {
        const BluetoothDevice *forget = find_device(bt, panel->forget);
        const BluetoothDevice *selected = forget ? forget : find_device(bt, bt->selected);
        const char *name = selected ? selected->label : "device";
        char message[192];
        if (forget)
            snprintf(message, sizeof(message), "Forget %s?", name);
        else if (bt->auth == BT_AUTH_DISPLAY)
            snprintf(message, sizeof(message), "Enter %s on %s", bt->code, name);
        else if (bt->auth == BT_AUTH_CONFIRM)
            snprintf(message, sizeof(message), "Confirm %s for %s", bt->code, name);
        else if (bt->auth == BT_AUTH_AUTHORIZE)
            snprintf(message, sizeof(message), "Authorize %s?", name);
        else
            snprintf(message, sizeof(message), "%s for %s", bt->auth == BT_AUTH_PIN ? "PIN" : "Passkey", name);
        prompt_draw(panel, cr, (PanelRect){left, area.y + DETAIL_HEAD, inner, PROMPT_HEIGHT}, message,
                    forget                        ? "Forget"
                    : bt->auth == BT_AUTH_DISPLAY ? NULL
                                                  : "Confirm",
                    panel->input_kind != EDIT_NONE, alpha, section, interactive);
        if (interactive && !forget && panel->submit.height > 0) panel->drawn_auth = bt->auth_serial;
    }

    PanelRect viewport = {left, top, inner, fmax(0, bottom - top)};
    if (interactive) panel->viewport = viewport;
    if (viewport.height <= 0) return;

    bool password = wireless && panel->input_kind == EDIT_WIFI;
    unsigned count = wireless ? (wifi->rows ? wifi->rows->len : 0) : (bt->devices ? bt->devices->len : 0);
    unsigned password_row = count;
    if (password) {
        for (unsigned i = 0; i < count; i++) {
            const WifiAccessPoint *ap = &g_array_index(wifi->rows, WifiAccessPoint, i);
            if (!strcmp(ap->path, wifi->selected.path)) {
                password_row = i;
                break;
            }
        }
        if (password_row == count) count++;
    }

    if (!count) {
        const char *empty =
            wireless ? (wifi->state.enabled && wifi->state.hardware && *wifi->state.device ? "No networks found"
                                                                                           : wifi_status(wifi))
                     : (!*bt->adapter ? "Unavailable"
                        : bt->powered ? "No devices found"
                                      : "Off");
        cairo_save(cr);
        clip_box(cr, viewport);
        label(panel, cr, empty, (PanelRect){left, top, inner, fmin(ROW_HEIGHT, viewport.height)}, alpha, TEXT_SECONDARY,
              PANGO_ALIGN_LEFT);
        cairo_restore(cr);
        return;
    }

    double content = list_height(panel, section, count) + (password ? PROMPT_STEP : 0);
    double *scroll = &panel->scroll[wireless ? 0 : 1];
    double max_scroll = fmax(0, content - viewport.height);
    if (interactive) panel->max_scroll = max_scroll;
    if (interactive && password && panel->reveal_input && viewport.height >= ROW_HEIGHT + PROMPT_STEP - 1) {
        double row_top = detail_span(panel, section, password_row);
        double after_row = detail_span(panel, section, password_row + 1);
        *scroll = fmin(fmax(0, after_row + PROMPT_STEP - viewport.height), row_top);
        panel->reveal_input = false;
    }
    *scroll = fmin(fmax(0, *scroll), max_scroll);

    cairo_save(cr);
    clip_box(cr, viewport);
    double y = top - *scroll;
    for (unsigned i = 0; i < count; i++) {
        double height = ROW_HEIGHT;
        if (wireless && i < wifi->rows->len)
            height = wifi_row_height(&g_array_index(wifi->rows, WifiAccessPoint, i));
        else if (!wireless && i < bt->devices->len)
            height = bt_row_height(&g_array_index(bt->devices, BluetoothDevice, i));
        bool prompt = password && i == password_row;
        if (y + height > top && y < bottom) {
            PanelRect box = {left, y, inner, height};
            unsigned hit_index = panel->hit_count;
            if (wireless) {
                const WifiAccessPoint *ap =
                    i < wifi->rows->len ? &g_array_index(wifi->rows, WifiAccessPoint, i) : &wifi->selected;
                bool chosen = !strcmp(ap->path, wifi->selected.path) && wifi->operation != WIFI_IDLE;
                bool hovered = interactive && panel->hover == (int)hit_index;
                row_draw(panel, cr, box, ICON_WIFI, ap->strength, ap->label, chosen, ap->connected,
                         network_auth(ap) != WIFI_OPEN, false, hovered, alpha);
                if (interactive) row_hit(panel, box, (PanelRect){0}, ap->path);
            } else {
                const BluetoothDevice *device = &g_array_index(bt->devices, BluetoothDevice, i);
                bool chosen = !strcmp(device->path, bt->selected) || device == find_device(bt, panel->forget);
                bool hovered = interactive && panel->hover == (int)hit_index;
                enum icon icon = strstr(device->icon, "audio") || strstr(device->icon, "head") ? ICON_AUDIO
                                 : strstr(device->icon, "input")                               ? ICON_INPUT
                                 : strstr(device->icon, "phone")                               ? ICON_PHONE
                                                                                               : ICON_BT;
                row_draw(panel, cr, box, icon, 100, device->label, chosen, device->connected, false, device->paired,
                         hovered, alpha);
                if (interactive)
                    row_hit(panel, box,
                            device->paired ? (PanelRect){box.x + box.width - 76, y, 50, height} : (PanelRect){0},
                            device->path);
            }
        }
        y += height + ROW_GAP;
        if (prompt) {
            if (y + PROMPT_HEIGHT > top && y < bottom) {
                prompt_draw(panel, cr, (PanelRect){left, y, inner, PROMPT_HEIGHT}, "Wi-Fi password", "Connect", true,
                            alpha, section, interactive);
            }
            y += PROMPT_STEP;
        }
    }
    cairo_restore(cr);
}

static void format_capacity(char *out, size_t size, double used, double total)
{
    double divisor = 1;
    const char *unit = "B";
    if (total >= 1e12) {
        divisor = 1e12;
        unit = "TB";
    } else if (total >= 1e9) {
        divisor = 1e9;
        unit = "GB";
    } else if (total >= 1e6) {
        divisor = 1e6;
        unit = "MB";
    } else if (total >= 1e3) {
        divisor = 1e3;
        unit = "KB";
    }
    double u = used / divisor, t = total / divisor;
    if (t < 10)
        snprintf(out, size, "%.1f / %.1f %s", u, t, unit);
    else
        snprintf(out, size, "%.0f / %.0f %s", u, t, unit);
}

static void cpu_graph_draw(const ControlPanel *panel, cairo_t *cr, PanelRect box, double alpha)
{
    const struct monitor *monitor = &panel->monitor;
    double left = box.x + CARD_PADDING, right = box.x + box.width - CARD_PADDING;
    double top = box.y + CPU_GRAPH_TOP, bottom = box.y + CPU_GRAPH_TOP + CPU_GRAPH_HEIGHT;
    double width = right - left, height = bottom - top;

    cairo_save(cr);
    cairo_set_line_width(cr, 1);
    double dash[] = {3, 4};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_set_source_rgba(cr, .188, .188, .188, alpha); // #303030
    for (int i = 1; i <= 3; i++) {
        double y = top + height * i / 4.0;
        cairo_move_to(cr, left, y);
        cairo_line_to(cr, right, y);
    }
    cairo_stroke(cr);
    cairo_restore(cr);

    unsigned count = monitor->count;
    if (count < 2) return;
    double spacing = width / (MONITOR_SAMPLES - 1);
    cairo_set_line_width(cr, 1.5);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_new_path(cr);
    for (unsigned i = 0; i < count; i++) {
        unsigned index = (monitor->head + MONITOR_SAMPLES - count + i) % MONITOR_SAMPLES;
        double x = left + i * spacing;
        double y = bottom - monitor->samples[index] / 100.0 * height;
        if (i == 0)
            cairo_move_to(cr, x, y);
        else
            cairo_line_to(cr, x, y);
    }
    cairo_stroke(cr);

    // Translucent fill beneath the line.
    cairo_new_path(cr);
    cairo_move_to(cr, left, bottom);
    for (unsigned i = 0; i < count; i++) {
        unsigned index = (monitor->head + MONITOR_SAMPLES - count + i) % MONITOR_SAMPLES;
        cairo_line_to(cr, left + i * spacing, bottom - monitor->samples[index] / 100.0 * height);
    }
    cairo_line_to(cr, left + (count - 1) * spacing, bottom);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, .06 * alpha);
    cairo_fill(cr);
}

static void cpu_card_draw(const ControlPanel *panel, cairo_t *cr, PanelRect box, double alpha)
{
    const struct monitor *monitor = &panel->monitor;
    fill(cr, box, CARD_RADIUS, "#191919", alpha);
    double left = box.x + CARD_PADDING, right = box.x + box.width - CARD_PADDING;
    double top = box.y + CARD_PADDING;
    icon_draw(cr, ICON_CPU, left, top, CARD_ICON, "#eeeeee", alpha, 100);
    label(panel, cr, "CPU", (PanelRect){left + 26, top, right - left - 26, 18}, alpha, TEXT_CARD, PANGO_ALIGN_LEFT);
    if (monitor->cpu_temp_valid) {
        char temp[16];
        snprintf(temp, sizeof(temp), "%.0f°C", monitor->cpu_temp);
        label(panel, cr, temp, (PanelRect){left, top, right - left, 18}, alpha, TEXT_SECONDARY, PANGO_ALIGN_RIGHT);
    }

    char usage[16];
    snprintf(usage, sizeof(usage), "%.0f%%", monitor->cpu_usage);
    PangoLayout *layout = draw_text_layout(cr, usage, "Inter Bold 24px");
    text_draw(panel, cr, layout, (PanelRect){left, box.y + 38, right - left, 30}, alpha, "#ffffff", PANGO_ALIGN_LEFT);
    g_object_unref(layout);

    cpu_graph_draw(panel, cr, box, alpha);
    label(panel, cr, "Last 60 seconds", (PanelRect){left, box.y + box.height - CARD_PADDING - 16, right - left, 16},
          alpha, TEXT_SECONDARY, PANGO_ALIGN_LEFT);
}

static void drive_card_draw(const ControlPanel *panel, cairo_t *cr, PanelRect box, double alpha)
{
    const struct monitor *monitor = &panel->monitor;
    fill(cr, box, CARD_RADIUS, "#191919", alpha);
    double left = box.x + CARD_PADDING, right = box.x + box.width - CARD_PADDING;
    double top = box.y + CARD_PADDING;
    icon_draw(cr, ICON_DRIVE, left, top, CARD_ICON, "#eeeeee", alpha, 100);
    label(panel, cr, "Drive", (PanelRect){left + 26, top, right - left - 26, 18}, alpha, TEXT_CARD, PANGO_ALIGN_LEFT);
    if (*monitor->drive_type)
        label(panel, cr, monitor->drive_type, (PanelRect){left, top, right - left, 18}, alpha, TEXT_SECONDARY,
              PANGO_ALIGN_RIGHT);

    double cx = box.x + box.width / 2, cy = box.y + DRIVE_RING_CENTER;
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, DRIVE_RING_RADIUS, 0, 2 * M_PI);
    cairo_set_line_width(cr, DRIVE_RING_STROKE);
    cairo_set_source_rgba(cr, .2, .2, .2, alpha); // #333333
    cairo_stroke(cr);
    double fraction = panel->drive.value / 100.0;
    if (fraction > 0.001) {
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, DRIVE_RING_RADIUS, -M_PI / 2, -M_PI / 2 + 2 * M_PI * fraction);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_source_rgba(cr, .933, .933, .933, alpha); // #EEEEEE
        cairo_stroke(cr);
    }
    cairo_restore(cr);

    char usage[16];
    snprintf(usage, sizeof(usage), "%.0f%%", panel->drive.value);
    PangoLayout *layout = draw_text_layout(cr, usage, "Inter Bold 17px");
    text_draw(panel, cr, layout, (PanelRect){cx - 40, cy - 14, 80, 28}, alpha, "#ffffff", PANGO_ALIGN_CENTER);
    g_object_unref(layout);

    char capacity[64];
    format_capacity(capacity, sizeof(capacity), monitor->drive_used, monitor->drive_total);
    label(panel, cr, capacity, (PanelRect){left, box.y + box.height - CARD_PADDING - 16, right - left, 16}, alpha,
          TEXT_SECONDARY, PANGO_ALIGN_CENTER);
}

static void system_content_draw(const ControlPanel *panel, cairo_t *cr, PanelRect area, double alpha)
{
    double card_w = (area.width - CARD_GAP) / 2;
    cpu_card_draw(panel, cr, (PanelRect){area.x, area.y, card_w, area.height}, alpha);
    drive_card_draw(panel, cr, (PanelRect){area.x + card_w + CARD_GAP, area.y, card_w, area.height}, alpha);
}

static void content_draw(ControlPanel *panel, cairo_t *cr, PanelRect area, enum control_section section, double alpha,
                         bool interactive)
{
    if (section == CONTROL_SYSTEM)
        system_content_draw(panel, cr, area, alpha);
    else
        detail_draw(panel, cr, area, alpha, section, interactive);
}

static void volume_bar_draw(ControlPanel *panel, cairo_t *cr, PanelRect box)
{
    bool ready = audio_is_ready();
    int percent = panel->volume_dragging ? panel->volume_preview : audio_get_volume();
    bool muted = !ready || audio_get_muted();
    double mid = box.y + box.height / 2;
    PanelRect track = {box.x + 44, box.y, box.width - 102, box.height};
    if (ready) panel->volume_track = track;

    fill(cr, box, CARD_RADIUS, "#191919", 1);
    icon_draw(cr, muted ? ICON_MUTED : ICON_VOLUME, box.x + CARD_PADDING, mid - CARD_ICON / 2.0, CARD_ICON,
              muted ? "#888888" : "#eeeeee", 1, 0);
    double length = track.width * CLAMP(percent / (double)AUDIO_MAX_VOLUME, 0, 1);
    fill(cr, (PanelRect){track.x, mid - 2, track.width, 4}, 2, "#444444", 1);
    if (ready) {
        const char *color = muted ? "#888888" : "#eeeeee";
        if (length > 0) fill(cr, (PanelRect){track.x, mid - 2, length, 4}, 2, color, 1);
        fill(cr, (PanelRect){track.x + length - 5, mid - 5, 10, 10}, 5, color, 1);
    }
    char label_text[16] = "—";
    if (ready) snprintf(label_text, sizeof(label_text), "%d%%", percent);
    label(panel, cr, label_text, (PanelRect){box.x + box.width - 50, box.y, 38, box.height}, 1, TEXT_SECONDARY,
          PANGO_ALIGN_RIGHT);
}

void control_draw(ControlPanel *panel, cairo_t *cr, double width, double height)
{
    control_time(panel);
    panel->clock = panel->handle = panel->viewport = panel->editor = panel->submit = panel->cancel =
        panel->volume_track = (PanelRect){0};
    panel->card[0] = panel->card[1] = panel->toggle[0] = panel->toggle[1] = (PanelRect){0};
    panel->hit_count = 0;
    panel->drawn_auth = 0;
    double left = PADDING, right = width - PADDING, inner = right - left;
    if (inner < 180) return;

    double header_y = HEADER_CENTER - HEADER_HEIGHT / 2.0;
    header_draw(panel, cr, (PanelRect){left, header_y, inner, HEADER_HEIGHT}, 1);
    double card_y = CARD_TOP, card_w = (inner - CARD_GAP) / 2;
    card_draw(panel, cr, (PanelRect){left, card_y, card_w, CARD_HEIGHT}, 0, 1);
    card_draw(panel, cr, (PanelRect){right - card_w, card_y, card_w, CARD_HEIGHT}, 1, 1);

    double handle_y = height - HANDLE_BOTTOM - HANDLE_HEIGHT;
    double content_y = card_y + CARD_HEIGHT + SECTION_GAP;
    double volume_y = handle_y - SECTION_GAP - VOLUME_HEIGHT;
    PanelRect content = {left, content_y, inner, volume_y - SECTION_GAP - content_y};
    if (content.height > 0) {
        bool fading = animation_get_running(&panel->transition);
        double progress = fading ? panel->transition.progress : 1;
        enum control_section incoming = panel->section;
        enum control_section outgoing = fading ? panel->previous_section : incoming;
        if (outgoing != incoming) {
            content_draw(panel, cr, content, outgoing, 1 - progress, false);
            content_draw(panel, cr, content, incoming, progress, true);
        } else {
            content_draw(panel, cr, content, incoming, 1, true);
        }
    }

    if (volume_y > content_y) volume_bar_draw(panel, cr, (PanelRect){left, volume_y, inner, VOLUME_HEIGHT});
    if (height >= content_y + HANDLE_HEIGHT) {
        double mid = width / 2;
        panel->handle = (PanelRect){mid - HANDLE_WIDTH / 2.0 - 4, handle_y - 5, HANDLE_WIDTH + 8, HANDLE_HEIGHT + 10};
        fill(cr, (PanelRect){mid - HANDLE_WIDTH / 2.0, handle_y, HANDLE_WIDTH, HANDLE_HEIGHT}, HANDLE_HEIGHT / 2.0,
             "#666666", 1);
    }
}

static void submit(ControlPanel *panel)
{
    BluetoothService *bt = &panel->services->bluetooth;
    if (panel->section == CONTROL_BLUETOOTH && !*panel->forget && (!bt->prompt || panel->drawn_auth != bt->auth_serial))
        return;
    char input[sizeof(panel->input)];
    memcpy(input, panel->input, sizeof(input));
    clear_input(panel);
    if (panel->section == CONTROL_WIFI)
        network_submit(&panel->services->network, input);
    else if (*panel->forget) {
        bluetooth_select(bt, panel->forget, true);
        panel->forget[0] = '\0';
    } else
        bluetooth_authorize(bt, input);
    explicit_bzero(input, sizeof(input));
}

static bool cancel_editor(ControlPanel *panel)
{
    if (panel->section == CONTROL_WIFI) {
        enum wifi_operation operation = panel->services->network.operation;
        if (operation != WIFI_PASSWORD && operation != WIFI_LOOKUP) return false;
        network_cancel_input(&panel->services->network);
    } else if (panel->section == CONTROL_BLUETOOTH) {
        if (*panel->forget)
            panel->forget[0] = '\0';
        else if (panel->services->bluetooth.operation == BT_PAIR)
            bluetooth_cancel_pairing(&panel->services->bluetooth);
        else
            return false;
    } else
        return false;
    clear_input(panel);
    return true;
}

static enum control_result back(ControlPanel *panel)
{
    if (panel->section == CONTROL_SYSTEM) return CONTROL_BACK;
    set_section(panel, CONTROL_SYSTEM);
    return CONTROL_HANDLED;
}

static bool panel_contains(PanelRect rect, double x, double y)
{
    return x >= rect.x && y >= rect.y && x < rect.x + rect.width && y < rect.y + rect.height;
}

bool control_hit(const ControlPanel *panel, double x, double y)
{
    if (panel_contains(panel->clock, x, y) || panel_contains(panel->handle, x, y) ||
        panel_contains(panel->submit, x, y) || panel_contains(panel->cancel, x, y) ||
        panel_contains(panel->volume_track, x, y))
        return true;
    for (int i = 0; i < 2; i++)
        if (panel_contains(panel->card[i], x, y)) return true;
    for (unsigned i = 0; i < panel->hit_count; i++)
        if (panel_contains(panel->hits[i].row, x, y)) return true;
    return false;
}

enum control_result control_pointer(ControlPanel *panel, enum control_pointer_event event, double x, double y,
                                    double scroll, bool discrete)
{
    bool start_drag = event == POINTER_PRESS && panel_contains(panel->volume_track, x, y);
    if (start_drag || (panel->volume_dragging && (event == POINTER_MOTION || event == POINTER_RELEASE))) {
        if (panel->volume_track.width > 0) {
            double fraction = (x - panel->volume_track.x) / panel->volume_track.width;
            int percent = lround(AUDIO_MAX_VOLUME * CLAMP(fraction, 0, 1));
            if (percent != (start_drag ? audio_get_volume() : panel->volume_preview)) audio_set_volume(percent);
            panel->volume_preview = percent;
        }
        panel->volume_dragging = event != POINTER_RELEASE;
        return CONTROL_HANDLED;
    }
    if (event == POINTER_SCROLL && panel->section != CONTROL_SYSTEM && panel_contains(panel->viewport, x, y)) {
        double *position = &panel->scroll[panel->section - 1];
        *position = fmin(panel->max_scroll, fmax(0, *position + scroll * (discrete ? 18 : 1)));
        return CONTROL_HANDLED;
    }
    if (event == POINTER_MOTION) {
        int hover = -1;
        for (unsigned i = 0; panel->section != CONTROL_SYSTEM && i < panel->hit_count; i++) {
            if (panel_contains(panel->hits[i].row, x, y)) {
                hover = (int)i;
                break;
            }
        }
        if (hover == panel->hover) return CONTROL_IGNORED;
        panel->hover = hover;
        return CONTROL_HANDLED;
    }
    if (event != POINTER_PRESS) return CONTROL_IGNORED;
    if (panel_contains(panel->clock, x, y)) return CONTROL_BACK;
    if (panel_contains(panel->handle, x, y)) return back(panel);
    for (int i = 0; i < 2; i++) {
        if (panel_contains(panel->toggle[i], x, y)) {
            if (i)
                bluetooth_toggle(&panel->services->bluetooth);
            else
                network_toggle(&panel->services->network);
            return CONTROL_HANDLED;
        }
        if (panel_contains(panel->card[i], x, y)) {
            set_section(panel, panel->section == (enum control_section)(i + 1) ? CONTROL_SYSTEM
                                                                              : (enum control_section)(i + 1));
            return CONTROL_HANDLED;
        }
    }
    if (panel->section == CONTROL_SYSTEM) return CONTROL_IGNORED;
    if (panel_contains(panel->submit, x, y)) {
        submit(panel);
        return CONTROL_HANDLED;
    }
    if (panel_contains(panel->cancel, x, y)) {
        cancel_editor(panel);
        return CONTROL_HANDLED;
    }
    if (panel_contains(panel->editor, x, y)) return CONTROL_HANDLED;
    if (panel->input_kind || *panel->forget ||
        (panel->section == CONTROL_BLUETOOTH && panel->services->bluetooth.auth != BT_AUTH_NONE))
        return CONTROL_IGNORED;
    for (unsigned i = 0; i < panel->hit_count; i++) {
        const struct control_hit *hit = &panel->hits[i];
        if (!panel_contains(hit->row, x, y)) continue;
        if (panel->section == CONTROL_WIFI)
            network_select(&panel->services->network, hit->path);
        else if (panel_contains(hit->forget, x, y)) {
            if (panel->services->bluetooth.operation == BT_IDLE) strcpy(panel->forget, hit->path);
        } else
            bluetooth_select(&panel->services->bluetooth, hit->path, false);
        return CONTROL_HANDLED;
    }
    return CONTROL_IGNORED;
}

enum control_result control_key(ControlPanel *panel, uint32_t key, const char *text, bool ctrl)
{
    if (key == XKB_KEY_Escape) return cancel_editor(panel) ? CONTROL_HANDLED : back(panel);
    if ((key == XKB_KEY_Return || key == XKB_KEY_KP_Enter) &&
        (panel->input_kind || *panel->forget ||
         (panel->section == CONTROL_BLUETOOTH && panel->services->bluetooth.prompt))) {
        submit(panel);
        return CONTROL_HANDLED;
    }
    if (!panel->input_kind) return CONTROL_IGNORED;
    char *cursor = panel->input + panel->caret;
    char *prev = panel->caret ? g_utf8_prev_char(cursor) : cursor;
    char *next = *cursor ? g_utf8_next_char(cursor) : cursor;
    if (key == XKB_KEY_Left)
        panel->caret = prev - panel->input;
    else if (key == XKB_KEY_Right)
        panel->caret = next - panel->input;
    else if (key == XKB_KEY_BackSpace || key == XKB_KEY_Delete) {
        char *start = key == XKB_KEY_Delete ? cursor : ctrl ? panel->input : prev;
        char *end = key == XKB_KEY_Delete ? next : cursor;
        memmove(start, end, strlen(end) + 1);
        panel->caret = start - panel->input;
        size_t length = strlen(panel->input);
        explicit_bzero(panel->input + length, sizeof(panel->input) - length);
    } else if (!ctrl && *text && g_unichar_isprint(g_utf8_get_char(text)) &&
               strlen(panel->input) + strlen(text) < sizeof(panel->input)) {
        size_t size = strlen(text);
        memmove(cursor + size, cursor, strlen(cursor) + 1);
        memcpy(cursor, text, size);
        panel->caret += size;
    } else
        return CONTROL_IGNORED;
    return CONTROL_HANDLED;
}
