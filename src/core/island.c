#include "island.h"
#include "backend/input.h"
#include "backend/surface.h"
#include "component/style.h"
#include "service/workspaces.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

enum { island_margin = 4 };

static void on_special(void *data, bool active)
{
    struct island *self = data;
    static const struct component_style hidden = {0};
    // Keep VIEW_CLOCK as the idle state so existing transitions blend to and from zero.
    self->styles[VIEW_CLOCK] = active ? &hidden : clock_get_style();
    self->volume.compact_width = self->styles[VIEW_CLOCK]->width;
    surface_set_exclusive_zone(self->surface, active ? 0 : lround(clock_get_style()->height) - island_margin);
    surface_update(self->surface);
}

static bool is_notice(enum island_view view)
{
    return view == VIEW_SONG || view == VIEW_WORKSPACE || view == VIEW_CAPTURE_NOTICE || view == VIEW_NOTIFICATION;
}

static void arm_notice(struct island *self)
{
    timer_start(&self->notice_timer, self->view == VIEW_NOTIFICATION ? 2500 : 1500, 0);
}

static void on_notification(void *data)
{
    struct island *self = data;
    const struct notification *item = notifications_front(&self->notifications);
    if (!item) {
        if (self->view == VIEW_NOTIFICATION) island_set_view(self, VIEW_CLOCK);
        return;
    }
    if (self->view != VIEW_NOTIFICATION &&
        (self->view != VIEW_CLOCK || animation_get_running(&self->transition) || self->capture.phase != CAP_IDLE ||
         self->volume.visible || self->volume.opacity > 0))
        return;
    notification_set_message(&self->notification, item->text, item->icon, item->desktop_entry);
    island_set_view(self, VIEW_NOTIFICATION);
}

static void close_notification(struct island *self, enum notification_close_reason reason)
{
    const struct notification *item = notifications_front(&self->notifications);
    if (item) notifications_close(&self->notifications, item->id, reason);
}

static struct component_style get_layout(const struct island *self)
{
    struct component_style layout = component_blend_styles(self->styles, self->opacity, VIEW_COUNT);
    layout.height += (self->launcher.height - self->styles[VIEW_LAUNCHER]->height) * self->opacity[VIEW_LAUNCHER];
    layout.width = fmin(layout.width, self->surface->width);
    layout.height = fmin(layout.height, self->surface->height);
    return layout;
}

static double layout_x(const struct island *self, double width)
{
    return (self->surface->width - width) / 2;
}

static int pointer_hit(const struct island *self)
{
    if (self->opacity[self->view] < 0.5 || input_get_surface(self->input) != self->surface->wl_surface) return 0;
    struct component_style layout = get_layout(self);
    double x = self->pointer_x - layout_x(self, layout.width);
    if (self->view == VIEW_CAPTURE || self->view == VIEW_RECORDING)
        return capture_hit(&self->capture, layout.width, x, self->pointer_y);
    if (self->view == VIEW_CONTROL) return control_hit(&self->control, x, self->pointer_y);
    if (self->view == VIEW_POWER) return power_hit(&self->power, layout.width, layout.height, x, self->pointer_y);
    if (self->view == VIEW_LAUNCHER)
        return launcher_hit(&self->launcher, layout.width, layout.height, x, self->pointer_y);
    if (self->view == VIEW_WALLPAPER)
        return 1 + wallpaper_hit(&self->wallpaper, layout.width, layout.height, x, self->pointer_y);
    if (self->view == VIEW_MUSIC) return music_panel_hit(&self->music, layout.width, x, self->pointer_y);
    if (self->view == VIEW_HOME) return home_get_hit(&self->home, layout.width, layout.height, x, self->pointer_y);
    if (self->view == VIEW_NOTIFICATION)
        return x >= 0 && x < layout.width && self->pointer_y >= 0 && self->pointer_y < layout.height;
    return 0;
}

static void on_control(void *data)
{
    struct island *self = data;
    surface_set_keyboard(self->surface, self->control.input_kind ? KEYBOARD_EXCLUSIVE : KEYBOARD_ON_DEMAND);
    surface_update(self->surface);
}

static void control_result(struct island *self, enum control_result result)
{
    if (result == CONTROL_BACK)
        island_set_view(self, VIEW_HOME);
    else if (result == CONTROL_HANDLED) {
        control_sync(&self->control);
        on_control(self);
    }
}

static void control_input(struct island *self, enum control_pointer_event event, double delta, bool discrete)
{
    double x = self->pointer_x - layout_x(self, get_layout(self).width);
    control_result(self, control_pointer(&self->control, event, x, self->pointer_y, delta, discrete));
}

static void on_motion(void *data, double x, double y)
{
    struct island *self = data;
    if (self->capture.phase == CAP_SELECT && input_get_surface(self->input) == self->capture.selection.wl_surface) {
        self->pointer_x = x;
        self->pointer_y = y;
        capture_drag(&self->capture, x, y);
        return;
    }
    if (self->wait_for_leave || input_get_surface(self->input) != self->surface->wl_surface) return;
    self->pointer_x = x;
    self->pointer_y = y;
    if (self->view == VIEW_CONTROL) {
        control_input(self, POINTER_MOTION, 0, false);
    } else if (self->view == VIEW_POWER) {
        if (power_hover(&self->power, pointer_hit(self))) surface_update(self->surface);
    } else if (self->view == VIEW_LAUNCHER) {
        if (launcher_hover(&self->launcher, pointer_hit(self))) surface_update(self->surface);
    } else if (self->view == VIEW_WALLPAPER) {
        wallpaper_drag(&self->wallpaper, x);
    } else if (self->view == VIEW_MUSIC) {
        double width = get_layout(self).width;
        if (music_panel_hover(&self->music, width, x - layout_x(self, width), y)) surface_update(self->surface);
    } else if ((self->view == VIEW_CLOCK || self->view == VIEW_HOME) && !self->volume.visible) {
        island_set_view(self, VIEW_HOME);
    }
    input_set_hand_cursor(self->input, pointer_hit(self) != 0);
}

static void on_leave(void *data)
{
    struct island *self = data;
    self->wait_for_leave = false;
    if (self->view == VIEW_HOME || self->view == VIEW_CONTROL || self->view == VIEW_WALLPAPER ||
        self->view == VIEW_MUSIC || self->view == VIEW_LAUNCHER)
        island_set_view(self, VIEW_CLOCK);
}

static void on_button(void *data, uint32_t button, uint32_t state)
{
    struct island *self = data;
    if (input_get_surface(self->input) == self->volume.overlay.wl_surface) return;
    bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (self->capture.phase == CAP_SELECT) {
        if (button == BTN_RIGHT && pressed)
            capture_cancel(&self->capture);
        else if (button == BTN_LEFT)
            capture_select(&self->capture, self->pointer_x, self->pointer_y, pressed);
        return;
    }
    if (button == BTN_RIGHT && pressed && (self->view == VIEW_HOME || self->view == VIEW_CLOCK)) {
        island_set_view(self, VIEW_CAPTURE);
        return;
    }
    if (button != BTN_LEFT) return;
    int hit = pointer_hit(self);
    if (self->view == VIEW_CAPTURE || self->view == VIEW_RECORDING) {
        if (!pressed) return;
        if (capture_activate(&self->capture, hit))
            island_set_view(self, VIEW_CLOCK);
        else {
            if (self->capture.phase == CAP_HIDE) surface_set_keyboard(self->surface, KEYBOARD_NONE);
            surface_update(self->surface);
        }
        return;
    }
    if (self->view == VIEW_WALLPAPER) {
        if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
            wallpaper_release(&self->wallpaper, hit - 1);
            return;
        }
        struct component_style layout = get_layout(self);
        double x = self->pointer_x - layout_x(self, layout.width);
        bool focused = wallpaper_get_search_hit(&self->wallpaper, x, self->pointer_y);
        if (focused != wallpaper_get_focus(&self->wallpaper)) {
            wallpaper_set_focus(&self->wallpaper, focused);
            surface_update(self->surface);
        }
        if (wallpaper_get_carousel_hit(layout.height, self->pointer_y))
            wallpaper_press(&self->wallpaper, self->pointer_x);
        return;
    }
    if (self->view == VIEW_CONTROL) {
        if (!pressed || hit) control_input(self, pressed ? POINTER_PRESS : POINTER_RELEASE, 0, false);
        return;
    }
    if (!pressed) return;
    if (self->view == VIEW_NOTIFICATION) {
        if (hit) close_notification(self, NOTIFICATION_DISMISSED);
    } else if (self->view == VIEW_POWER) {
        if (power_activate(&self->power, hit))
            island_set_view(self, VIEW_CLOCK);
        else
            surface_update(self->surface);
    } else if (self->view == VIEW_LAUNCHER) {
        if (launcher_activate(&self->launcher, hit))
            island_set_view(self, VIEW_CLOCK);
        else
            surface_update(self->surface);
    } else if (self->view == VIEW_MUSIC) {
        if (hit == MUSIC_BACK) {
            island_set_view(self, VIEW_HOME);
            return;
        }
        if (music_panel_activate(&self->music, hit, self->pointer_y)) {
            island_set_view(self, VIEW_CLOCK);
            return;
        }
        surface_update(self->surface);
    } else if (self->view == VIEW_HOME && hit == HOME_CLOCK) {
        island_set_view(self, VIEW_CONTROL);
    } else if (self->view == VIEW_HOME && hit == HOME_MEDIA) {
        island_set_view(self, VIEW_MUSIC);
    } else if (self->view == VIEW_HOME && hit > 0) {
        char name[] = {'0' + hit, '\0'};
        workspaces_set_active(self->workspaces, name);
    }
}

static void on_scroll(void *data, double delta, bool discrete)
{
    struct island *self = data;
    struct wl_surface *focused = input_get_surface(self->input);
    if (focused == self->volume.overlay.wl_surface) {
        if (self->volume.visible && self->capture.phase == CAP_IDLE) volume_scroll(&self->volume, delta, discrete);
        return;
    }
    if (focused != self->surface->wl_surface) return;
    if (self->view == VIEW_HOME && self->capture.phase == CAP_IDLE) {
        volume_scroll(&self->volume, delta, discrete);
        return;
    }
    if (self->view == VIEW_CONTROL) control_input(self, POINTER_SCROLL, delta, discrete);
    if (self->view == VIEW_LAUNCHER) {
        launcher_scroll(&self->launcher, delta, discrete);
        surface_update(self->surface);
    }
    if (self->view == VIEW_WALLPAPER) wallpaper_scroll(&self->wallpaper, delta, discrete);
    if (self->view == VIEW_MUSIC && music_panel_scroll(&self->music, delta)) surface_update(self->surface);
}

static void on_music_close(uint64_t expirations, void *data)
{
    (void)expirations;
    struct island *self = data;
    if (self->view == VIEW_MUSIC) island_set_view(self, VIEW_CLOCK);
}

static void on_key(void *data, uint32_t sym, const char *text)
{
    struct island *self = data;
    if (self->view == VIEW_CONTROL) {
        control_result(self, control_key(&self->control, sym, text, input_get_shortcut_modifier(self->input)));
        return;
    }
    if (self->view == VIEW_POWER) {
        if (sym != XKB_KEY_Escape && input_get_shortcut_modifier(self->input)) return;
        if (power_key(&self->power, sym))
            island_set_view(self, VIEW_CLOCK);
        else
            surface_update(self->surface);
        return;
    }
    if (self->view == VIEW_CAPTURE) {
        if (sym == XKB_KEY_Escape) {
            if (self->capture.phase == CAP_SELECT)
                capture_cancel(&self->capture);
            else
                island_set_view(self, VIEW_CLOCK);
        }
        return;
    }
    if (self->view == VIEW_LAUNCHER) {
        if (launcher_key(&self->launcher, sym, text))
            island_set_view(self, VIEW_CLOCK);
        else
            surface_update(self->surface);
        return;
    }
    if (self->view == VIEW_MUSIC) {
        if (sym == XKB_KEY_Escape && !self->music.list.focused) {
            island_set_view(self, VIEW_CLOCK);
            return;
        }
        if (sym == XKB_KEY_space && !self->music.list.focused) {
            music_panel_activate(&self->music, MUSIC_TOGGLE, 0);
            // Give the Space key time to be released before giving focus back.
            timer_start(&self->music_close_timer, 200, 0);
        } else if (music_panel_key(&self->music, sym, text)) {
            island_set_view(self, VIEW_CLOCK);
            return;
        }
        surface_update(self->surface);
        return;
    }
    if (self->view != VIEW_WALLPAPER) return;
    if (sym == XKB_KEY_Escape && !wallpaper_get_focus(&self->wallpaper))
        island_set_view(self, VIEW_CLOCK);
    else
        wallpaper_key(&self->wallpaper, sym, text);
}

static const struct input_listener listener = {
    .motion = on_motion,
    .leave = on_leave,
    .button = on_button,
    .scroll = on_scroll,
    .key = on_key,
};

static void on_draw(struct surface *surface, cairo_t *cr)
{
    struct island *self = surface->data;
    if (self->capture.phase != CAP_IDLE && self->capture.phase != CAP_RECORDING) {
        surface_set_mouse_region(surface, 0, 0, 0, 0, 0);
        // Start the command only after the compositor has received a blank frame.
        if (self->capture.phase == CAP_HIDE) {
            self->capture.phase = CAP_READY;
            surface_reframe(surface);
        }
        return;
    }
    const struct workspace_component *workspace = home_get_workspace(&self->home);
    struct component_style layout = get_layout(self);
    if (layout.width < 1 || layout.height < 1) {
        surface_set_mouse_region(surface, 0, 0, 0, 0, 0);
        if (animation_get_running(&self->transition)) surface_reframe(surface);
        return;
    }
    double x = layout_x(self, layout.width);
    surface_set_mouse_region(surface, lround(x), 0, lround(layout.width), lround(layout.height), lround(layout.radius));
    input_set_hand_cursor(self->input, pointer_hit(self) != 0);
    cairo_save(cr);
    cairo_translate(cr, x, 0);
    component_draw_frame(cr, &layout);
    if (self->special.active && self->opacity[VIEW_CLOCK] > 0) {
        // Render contents at their natural size even when the animated frame is tiny.
        double scale = 1 - self->opacity[VIEW_CLOCK];
        cairo_scale(cr, scale, scale);
        layout.width /= scale;
        layout.height /= scale;
    }
    for (int i = 0; i < VIEW_COUNT; i++) {
        double alpha = self->opacity[i];
        if (alpha <= 0 || (i == VIEW_CLOCK && self->special.active)) continue;
        if (alpha < 1) cairo_push_group(cr);
        switch (i) {
        case VIEW_CLOCK:
            clock_draw(self->clock, cr, layout.width, layout.height);
            break;
        case VIEW_WORKSPACE:
            workspace_draw(workspace, cr, layout.width, layout.height);
            break;
        case VIEW_HOME:
            home_draw(&self->home, cr, layout.width, layout.height);
            break;
        case VIEW_SONG:
            music_panel_draw_notice(&self->music, cr, layout.width, layout.height);
            break;
        case VIEW_MUSIC:
            music_panel_draw(&self->music, cr, layout.width, layout.height);
            break;
        case VIEW_CAPTURE:
            capture_draw(&self->capture, cr, layout.width);
            break;
        case VIEW_RECORDING:
            capture_draw_record(&self->capture, cr);
            break;
        case VIEW_CAPTURE_NOTICE:
            capture_draw_notice(&self->capture, cr, layout.width);
            break;
        case VIEW_CONTROL:
            control_draw(&self->control, cr, layout.width, layout.height);
            break;
        case VIEW_POWER:
            power_draw(&self->power, cr, layout.width, layout.height);
            break;
        case VIEW_LAUNCHER:
            launcher_draw(&self->launcher, cr, layout.width, layout.height);
            break;
        case VIEW_WALLPAPER:
            wallpaper_draw(&self->wallpaper, cr, layout.width, layout.height);
            break;
        case VIEW_NOTIFICATION:
            notification_draw(&self->notification, cr, layout.width, layout.height);
            break;
        }
        if (alpha < 1) {
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr, alpha);
        }
    }
    cairo_restore(cr);
    if (animation_get_running(&self->transition) || control_animating(&self->control) ||
        animation_get_running(&self->capture.motion) || animation_get_running(&self->power.motion) ||
        animation_get_running(&self->launcher.selection) || animation_get_running(&self->launcher.resize) ||
        workspace_get_animating(workspace) || animation_get_running(&self->music.motion) ||
        animation_get_running(&self->wallpaper.motion))
        surface_reframe(surface);
}

static void on_frame(struct surface *surface, uint32_t time)
{
    island_update(surface->data, time);
}

static void on_timeout(uint64_t, void *data)
{
    struct island *self = data;
    if (self->view == VIEW_NOTIFICATION) {
        close_notification(self, NOTIFICATION_EXPIRED);
    } else if (self->view == VIEW_SONG) {
        bool hovered = !self->wait_for_leave && input_get_surface(self->input) == self->surface->wl_surface;
        island_set_view(self, hovered ? VIEW_HOME : VIEW_CLOCK);
    } else if (is_notice(self->view)) {
        island_set_view(self, VIEW_CLOCK);
    }
}

static void on_workspace(void *data, const char *name)
{
    struct island *self = data;
    bool notify = name && self->received_workspace;
    if (name) self->received_workspace = true;
    home_set_workspace(&self->home, name, self->opacity[VIEW_HOME] > 0);
    if (notify && self->view != VIEW_NOTIFICATION) {
        island_set_view(self, VIEW_WORKSPACE);
    } else if (!name && self->view == VIEW_WORKSPACE) {
        island_set_view(self, VIEW_CLOCK);
    } else {
        surface_update(self->surface);
    }
}

static bool on_audio_changed(void *data)
{
    struct island *self = data;
    if (self->view != VIEW_CONTROL) return false;
    surface_update(self->surface);
    return true;
}

static void on_volume(void *data, bool visible)
{
    if (visible)
        island_set_view(data, VIEW_CLOCK);
    else if (((struct island *)data)->view == VIEW_CLOCK)
        on_notification(data);
}

static void on_power(void *data, bool success)
{
    struct island *self = data;
    if (success && self->view == VIEW_POWER)
        island_set_view(self, VIEW_CLOCK);
    else if (!success && self->power.restore && self->view == VIEW_CLOCK)
        island_set_view(self, VIEW_POWER);
    else if (self->view == VIEW_POWER)
        surface_update(self->surface);
}

static void on_capture(void *data)
{
    struct island *self = data;
    if (self->capture.phase == CAP_HIDE || (self->capture.phase == CAP_RECORDING && self->view == VIEW_RECORDING)) {
        surface_update(self->surface);
        return;
    }
    if (self->view == VIEW_CAPTURE) {
        // The toolbar is already hidden; do not fade it back in after selection.
        memset(self->opacity, 0, sizeof(self->opacity));
        self->opacity[VIEW_CLOCK] = 1;
    }
    if (self->capture.phase == CAP_RECORDING)
        island_set_view(self, VIEW_RECORDING);
    else
        island_set_view(self, self->capture.service.notice[0] ? VIEW_CAPTURE_NOTICE : VIEW_CLOCK);
}

static void on_wallpaper(void *data, bool applied)
{
    struct island *self = data;
    if (applied)
        island_set_view(self, VIEW_CLOCK);
    else
        surface_update(self->surface);
}

static void on_playback(void *data, bool track_changed)
{
    struct island *self = data;
    if (self->view == VIEW_MUSIC) music_panel_sync(&self->music);
    if (track_changed && self->view != VIEW_WALLPAPER && self->view != VIEW_LAUNCHER && self->view != VIEW_CAPTURE &&
        self->view != VIEW_POWER && self->view != VIEW_CONTROL && self->view != VIEW_NOTIFICATION) {
        island_set_view(self, VIEW_SONG);
    } else if (self->opacity[VIEW_HOME] || self->opacity[VIEW_MUSIC] || self->opacity[VIEW_SONG]) {
        surface_update(self->surface);
    }
}

static void on_redraw(void *data)
{
    struct island *self = data;
    surface_update(self->surface);
}

static void on_clipboard(void *data, bool copied)
{
    struct island *self = data;
    if (self->view != VIEW_LAUNCHER) return;
    if (copied)
        island_set_view(self, VIEW_CLOCK);
    else
        surface_update(self->surface);
}

void island_init(struct island *self, struct event *event, struct surface *surface, struct input *input,
                 struct clock_component *clock, struct workspaces *workspaces, struct devices *devices)
{
    *self = (struct island){0};
    timer_init(&self->notice_timer, event, on_timeout, self);
    timer_init(&self->music_close_timer, event, on_music_close, self);
    self->surface = surface;
    self->input = input;
    self->clock = clock;
    self->workspaces = workspaces;
    self->view = VIEW_CLOCK;
    self->opacity[VIEW_CLOCK] = 1;
    const char *active = workspaces_get_active(workspaces);
    self->received_workspace = active != NULL;
    playback_init(&self->player, event, on_playback, self);
    music_panel_init(&self->music, &self->player, on_redraw, self);
    home_init(&self->home, clock, active, &self->player);
    control_init(&self->control, devices, on_control, self);
    launcher_init(&self->launcher, event, on_clipboard, self);
    power_init(&self->power, event, on_redraw, on_power, self);
    capture_init(&self->capture, event, surface->wayland, on_capture, self);
    wallpaper_init(&self->wallpaper, event, on_wallpaper, self);
    workspaces_set_listener(workspaces, on_workspace, self);
    clock_set_listener(clock, on_redraw, self);
    input_set_listener(input, &listener, self);
    surface_set_listener(surface, on_frame, on_draw, self);
    self->styles[VIEW_CLOCK] = clock_get_style();
    self->styles[VIEW_WORKSPACE] = workspace_get_style();
    self->styles[VIEW_HOME] = home_get_style();
    self->styles[VIEW_CONTROL] = control_get_style(&self->control);
    self->styles[VIEW_LAUNCHER] = launcher_get_style();
    self->styles[VIEW_POWER] = power_get_style();
    self->styles[VIEW_CAPTURE] = capture_get_style(&self->capture);
    self->styles[VIEW_RECORDING] = capture_get_record_style();
    self->styles[VIEW_CAPTURE_NOTICE] = capture_get_notice_style();
    self->styles[VIEW_MUSIC] = music_panel_get_style(&self->music);
    self->styles[VIEW_SONG] = music_panel_get_notice_style(&self->music);
    self->styles[VIEW_WALLPAPER] = wallpaper_get_style();
    notification_init(&self->notification);
    self->styles[VIEW_NOTIFICATION] = &self->notification.style;
    double width = 0, height = 0;
    for (int i = 0; i < VIEW_COUNT; i++) {
        width = fmax(width, self->styles[i]->width);
        height = fmax(height, fmax(self->styles[i]->height, self->styles[i]->max_height));
    }
    volume_init(&self->volume, event, surface->wayland, island_margin, clock_get_style()->width, on_volume,
                on_audio_changed, self);
    surface_set_size(surface, ceil(width), ceil(height));
    surface_set_anchor(surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    surface_set_margin(surface, island_margin, 0, 0, 0);
    special_workspace_init(&self->special, event, surface, on_special, self);
    on_special(self, self->special.active);
    wl_surface_commit(surface->wl_surface);
    notifications_init(&self->notifications, event, on_notification, self);
}

void island_update(struct island *self, uint32_t time)
{
    if (animation_get_running(&self->transition)) {
        animation_update(&self->transition, time);
        for (int i = 0; i < VIEW_COUNT; i++) {
            self->opacity[i] = animation_lerp(&self->transition, self->start[i], i == (int)self->view);
        }
        if (is_notice(self->view) && !animation_get_running(&self->transition)) arm_notice(self);
    }
    if (self->view == VIEW_CLOCK && !animation_get_running(&self->transition)) on_notification(self);
    home_update(&self->home, time);
    launcher_update(&self->launcher, time);
    power_update(&self->power, time);
    control_update(&self->control, time);
    capture_update(&self->capture, time);
    music_panel_update(&self->music, time);
    wallpaper_update(&self->wallpaper);
    surface_update(self->surface);
}

void island_destroy(struct island *self)
{
    special_workspace_destroy(&self->special);
    surface_set_listener(self->surface, NULL, NULL, NULL);
    input_set_listener(self->input, NULL, NULL);
    clock_set_listener(self->clock, NULL, NULL);
    workspaces_set_listener(self->workspaces, NULL, NULL);
    wallpaper_destroy(&self->wallpaper);
    home_destroy(&self->home);
    launcher_destroy(&self->launcher);
    power_destroy(&self->power);
    control_destroy(&self->control);
    capture_destroy(&self->capture);
    music_panel_destroy(&self->music);
    playback_destroy(&self->player);
    volume_destroy(&self->volume);
    notifications_destroy(&self->notifications);
    notification_destroy(&self->notification);
    timer_destroy(&self->notice_timer);
    timer_destroy(&self->music_close_timer);
    *self = (struct island){0};
}

static bool uses_keyboard(enum island_view view)
{
    return view == VIEW_MUSIC || view == VIEW_WALLPAPER || view == VIEW_LAUNCHER || view == VIEW_CAPTURE ||
           view == VIEW_POWER || view == VIEW_CONTROL;
}

void island_set_view(struct island *self, enum island_view view)
{
    if (self->capture.phase != CAP_IDLE && view != VIEW_RECORDING) return;
    if (view != VIEW_CLOCK) volume_set_visible(&self->volume, false);
    if (self->view == view) {
        if (is_notice(view)) {
            if (!animation_get_running(&self->transition)) arm_notice(self);
            surface_update(self->surface);
        }
        return;
    }
    if (is_notice(self->view)) timer_stop(&self->notice_timer);
    if (self->view == VIEW_CONTROL) control_set_visible(&self->control, false);
    if (view == VIEW_CONTROL) control_set_visible(&self->control, true);
    surface_set_keyboard(self->surface, view == VIEW_CONTROL  ? KEYBOARD_ON_DEMAND
                                        : uses_keyboard(view) ? KEYBOARD_EXCLUSIVE
                                                              : KEYBOARD_NONE);
    if (self->view == VIEW_MUSIC) {
        timer_stop(&self->music_close_timer);
        music_panel_close(&self->music);
    }
    if (self->view == VIEW_WALLPAPER) wallpaper_close(&self->wallpaper);
    if (self->view == VIEW_LAUNCHER) launcher_close(&self->launcher);
    if (view == VIEW_WALLPAPER) wallpaper_open(&self->wallpaper);
    if (view == VIEW_MUSIC) music_panel_open(&self->music);
    if (view == VIEW_LAUNCHER) launcher_open(&self->launcher);
    if (self->view == VIEW_POWER) power_close(&self->power);
    if (view == VIEW_POWER)
        power_open(&self->power);
    else if (view != VIEW_CLOCK)
        self->power.restore = false;
    if (view != VIEW_SONG)
        self->wait_for_leave = view == VIEW_CLOCK && input_get_surface(self->input) == self->surface->wl_surface;
    self->view = view;
    memcpy(self->start, self->opacity, sizeof(self->start));
    animation_init(&self->transition, 350);
    surface_update(self->surface);
}

void island_toggle(struct island *self, enum island_view view)
{
    island_set_view(self, island_get_view(self) == view ? VIEW_CLOCK : view);
}

enum island_view island_get_view(const struct island *self)
{
    return self->view;
}
