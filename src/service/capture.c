#include "capture.h"

#include <cairo.h>
#include <json-c/json.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

static bool installed(const char *name)
{
    g_autofree char *path = g_find_program_in_path(name);
    return path != NULL;
}

static void reset_signals(void *)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigprocmask(SIG_SETMASK, &mask, NULL);
}

static GSubprocess *spawn(const char *const *argv, GSubprocessFlags flags)
{
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(flags);
    g_subprocess_launcher_set_child_setup(launcher, reset_signals, NULL, NULL);
    return g_subprocess_launcher_spawnv(launcher, argv, NULL);
}

static GBytes *run(struct capture_service *self, const char *const *argv, GBytes *input)
{
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE;
    if (input) flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    g_autoptr(GSubprocess) child = spawn(argv, flags);
    if (!child) return NULL;
    GBytes *output = NULL;
    if (!g_subprocess_communicate(child, input, self->cancel, &output, NULL, NULL)) {
        g_subprocess_force_exit(child);
        return NULL;
    }
    if (!g_subprocess_get_successful(child)) g_clear_pointer(&output, g_bytes_unref);
    return output;
}

static char *text(struct capture_service *self, const char *const *argv, GBytes *input)
{
    g_autoptr(GBytes) bytes = run(self, argv, input);
    if (!bytes || !g_bytes_get_size(bytes)) return NULL;
    return g_strstrip(g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes)));
}

static bool copy(struct capture_service *self, GBytes *bytes, const char *type)
{
    if (!self->copy) return false;
    // The background clipboard owner must not inherit a pipe that we wait to read.
    g_autoptr(GSubprocess) child = spawn((const char *[]){"wl-copy", "--type", type, NULL},
                                         G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
    if (!child) return false;
    if (!g_subprocess_communicate(child, bytes, self->cancel, NULL, NULL, NULL)) {
        g_subprocess_force_exit(child);
        return false;
    }
    return g_subprocess_get_successful(child);
}

static char *output_path(bool video)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *dir =
        g_build_filename(g_get_home_dir(), video ? "Videos/Recordings" : "Pictures/Screenshots", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_autofree char *name =
        g_date_time_format(now, video ? "Recording-%Y%m%d-%H%M%S-%f.mp4" : "Screenshot-%Y%m%d-%H%M%S-%f.png");
    return g_build_filename(dir, name, NULL);
}

static json_object *hyprctl(struct capture_service *self, const char *command)
{
    g_autofree char *reply = text(self, (const char *[]){"hyprctl", "-j", command, NULL}, NULL);
    return reply ? json_tokener_parse(reply) : NULL;
}

static char *monitor(struct capture_service *self)
{
    if (!g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return NULL;
    json_object *list = hyprctl(self, "monitors");
    char *name = NULL;
    if (json_object_is_type(list, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(list); i++) {
            json_object *item = json_object_array_get_idx(list, i);
            if (json_object_get_boolean(json_object_object_get(item, "focused"))) {
                name = g_strdup(json_object_get_string(json_object_object_get(item, "name")));
                break;
            }
        }
    }
    json_object_put(list);
    return name;
}

static GBytes *window_boxes(struct capture_service *self)
{
    json_object *list = hyprctl(self, "clients");
    GString *boxes = g_string_new(NULL);
    if (json_object_is_type(list, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(list); i++) {
            json_object *item = json_object_array_get_idx(list, i);
            json_object *visible = json_object_object_get(item, "visible");
            if ((visible && !json_object_get_boolean(visible)) ||
                !json_object_get_boolean(json_object_object_get(item, "mapped")) ||
                json_object_get_boolean(json_object_object_get(item, "hidden")))
                continue;
            json_object *at = json_object_object_get(item, "at"), *size = json_object_object_get(item, "size");
            if (!json_object_is_type(at, json_type_array) || !json_object_is_type(size, json_type_array)) continue;
            g_string_append_printf(boxes, "%d,%d %dx%d\n", json_object_get_int(json_object_array_get_idx(at, 0)),
                                   json_object_get_int(json_object_array_get_idx(at, 1)),
                                   json_object_get_int(json_object_array_get_idx(size, 0)),
                                   json_object_get_int(json_object_array_get_idx(size, 1)));
        }
    }
    json_object_put(list);
    return g_string_free_to_bytes(boxes);
}

struct png_reader
{
    const guint8 *data;
    gsize remaining;
};

static cairo_status_t read_png(void *data, unsigned char *out, unsigned int size)
{
    struct png_reader *reader = data;
    if (size > reader->remaining) return CAIRO_STATUS_READ_ERROR;
    memcpy(out, reader->data, size);
    reader->data += size;
    reader->remaining -= size;
    return CAIRO_STATUS_SUCCESS;
}

static bool mask_freeform(struct capture_service *self, GBytes *bytes, const char *path)
{
    // Only the masked selection should ever reach disk.
    struct png_reader reader;
    reader.data = g_bytes_get_data(bytes, &reader.remaining);
    cairo_surface_t *source = cairo_image_surface_create_from_png_stream(read_png, &reader);
    double sx = (double)cairo_image_surface_get_width(source) / self->width;
    double sy = (double)cairo_image_surface_get_height(source) / self->height;
    double left = self->width, right = 0, top = self->height, bottom = 0;
    struct capture_point *points = (void *)self->points->data;
    for (guint i = 0; i < self->points->len; i++) {
        left = fmin(left, points[i].x);
        right = fmax(right, points[i].x);
        top = fmin(top, points[i].y);
        bottom = fmax(bottom, points[i].y);
    }
    cairo_surface_t *crop =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ceil((right - left) * sx), ceil((bottom - top) * sy));
    cairo_t *cr = cairo_create(crop);
    cairo_translate(cr, -left * sx, -top * sy);
    cairo_set_source_surface(cr, source, 0, 0);
    for (guint i = 0; i < self->points->len; i++) cairo_line_to(cr, points[i].x * sx, points[i].y * sy);
    cairo_close_path(cr);
    cairo_fill(cr);
    bool ok =
        cairo_status(cr) == CAIRO_STATUS_SUCCESS && cairo_surface_write_to_png(crop, path) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr);
    cairo_surface_destroy(crop);
    cairo_surface_destroy(source);
    return ok;
}

static void message(struct capture_service *self, const char *value, bool error)
{
    self->error = error;
    g_strlcpy(self->notice, value, sizeof(self->notice));
}

static void *execute(void *data)
{
    struct capture_service *self = data;
    enum capture_action action = self->action;
    g_autofree char *geometry = NULL, *output = NULL;
    if (action == CAP_RECT || action == CAP_REGION || action == CAP_OCR || action == CAP_WINDOW) {
        g_autoptr(GBytes) boxes = action == CAP_WINDOW ? window_boxes(self) : NULL;
        if (boxes && !g_bytes_get_size(boxes)) {
            message(self, "No windows", true);
            return NULL;
        }
        geometry = text(self, (const char *[]){"slurp", boxes ? "-r" : NULL, NULL}, boxes);
        if (!geometry || !*geometry) return NULL;
    } else if (action != CAP_PICKER)
        output = monitor(self);
    if (action == CAP_PICKER || action == CAP_OCR) {
        g_autofree char *value = NULL;
        if (action == CAP_PICKER) {
            value = text(self, (const char *[]){"hyprpicker", "-f", "hex", NULL}, NULL);
            if (!value || !*value) return NULL;
        } else {
            g_autoptr(GBytes) image = run(self, (const char *[]){"grim", "-g", geometry, "-", NULL}, NULL);
            if (image) value = text(self, (const char *[]){"tesseract", "stdin", "stdout", "-l", "eng", NULL}, image);
            if (!value || !*value) {
                message(self, "No text found", true);
                return NULL;
            }
        }
        g_autoptr(GBytes) bytes = g_bytes_new(value, strlen(value));
        if (copy(self, bytes, "text/plain;charset=utf-8"))
            message(self, action == CAP_OCR ? "Text copied" : value, false);
        else
            message(self, "Copy failed", true);
        return NULL;
    }
    bool video = action == CAP_REGION || action == CAP_RECORD;
    g_autofree char *path = output_path(video);
    const char *argv[9] = {video ? "wf-recorder" : "grim"};
    int n = 1;
    if (geometry || output) {
        argv[n++] = geometry ? "-g" : "-o";
        argv[n++] = geometry ? geometry : output;
    }
    if (video) {
        g_autofree char *audio = NULL;
        if (self->audio) {
            g_autofree char *sink = text(self, (const char *[]){"pactl", "get-default-sink", NULL}, NULL);
            if (!sink || !*sink) {
                message(self, "Audio unavailable", true);
                return NULL;
            }
            audio = g_strdup_printf("--audio=%s.monitor", sink);
            argv[n++] = audio;
        }
        argv[n++] = "-f";
        argv[n++] = path;
        GSubprocess *recorder = spawn(argv, G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
        if (!recorder) message(self, "Recording failed", true);
        return recorder;
    }
    argv[n++] = action == CAP_FREE ? "-" : path;
    g_autoptr(GBytes) result = run(self, argv, NULL);
    if (!result || (action == CAP_FREE && !mask_freeform(self, result, path))) {
        remove(path);
        message(self, "Screenshot failed", true);
        return NULL;
    }
    g_autoptr(GMappedFile) file = g_mapped_file_new(path, FALSE, NULL);
    g_autoptr(GBytes) bytes = file ? g_mapped_file_get_bytes(file) : NULL;
    message(self, bytes && copy(self, bytes, "image/png") ? "Saved and copied" : "Screenshot saved", false);
    return NULL;
}

static void *wait_recording(void *data)
{
    struct capture_service *self = data;
    bool ok = g_subprocess_wait_check(self->recorder, NULL, NULL);
    return GINT_TO_POINTER(ok);
}

static void complete(void *data, void *result)
{
    struct capture_service *self = data;
    if (self->recorder) {
        g_clear_object(&self->recorder);
        message(self, result ? "Recording saved" : "Recording failed", !result);
    } else if (result) {
        self->recorder = result;
        self->started = g_get_monotonic_time();
        load_job_init(&self->job, self->event, wait_recording, self, complete, self);
    }
    self->changed(self->data);
}

void capture_service_init(struct capture_service *self, struct event *event, void (*changed)(void *), void *data)
{
    *self = (struct capture_service){.event = event,
                                     .changed = changed,
                                     .data = data,
                                     .points = g_array_new(FALSE, FALSE, sizeof(struct capture_point)),
                                     .cancel = g_cancellable_new(),
                                     .copy = installed("wl-copy")};
    bool grim = installed("grim"), slurp = installed("slurp"), recorder = installed("wf-recorder");
    self->available[CAP_RECT] = grim && slurp;
    self->available[CAP_WINDOW] = grim && slurp && installed("hyprctl") && g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
    self->available[CAP_FREE] = self->available[CAP_FULL] = grim;
    self->available[CAP_REGION] = recorder && slurp;
    self->available[CAP_RECORD] = recorder;
    self->available[CAP_OCR] = grim && slurp && installed("tesseract") && self->copy;
    self->available[CAP_PICKER] = installed("hyprpicker") && self->copy;
    self->can_audio = recorder && installed("pactl");
}

void capture_service_update(struct capture_service *self, enum capture_action action)
{
    self->action = action;
    self->notice[0] = 0;
    load_job_init(&self->job, self->event, execute, self, complete, self);
}

void capture_service_destroy(struct capture_service *self)
{
    g_cancellable_cancel(self->cancel);
    capture_service_stop(self);
    void *result = load_job_destroy(&self->job);
    if (!self->recorder && result) {
        self->recorder = result;
        capture_service_stop(self);
    }
    g_clear_object(&self->recorder);
    g_object_unref(self->cancel);
    g_array_unref(self->points);
    *self = (struct capture_service){0};
}

void capture_service_stop(struct capture_service *self)
{
    if (self->recorder) g_subprocess_send_signal(self->recorder, SIGINT);
}
