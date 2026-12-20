#include "clipboard.h"
#include "core/image.h"

#include <signal.h>
#include <string.h>

enum {
    LIST_LIMIT = 2 * 1024 * 1024,
    CLIP_LIMIT = 32 * 1024 * 1024,
    THUMBNAIL_LIMIT = 16 * 1024 * 1024,
    MAX_ENTRIES = 2000,
    MAX_THUMBNAILS = 24,
};

struct entry
{
    char *id, *preview;
    cairo_surface_t *thumbnail;
    uint64_t thumbnail_used;
    bool image, thumbnail_done;
};

static void entry_free(void *data)
{
    struct entry *entry = data;
    if (entry->thumbnail) cairo_surface_destroy(entry->thumbnail);
    g_free(entry->id);
    g_free(entry->preview);
    g_free(entry);
}

static void reset_signals(void *)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigprocmask(SIG_SETMASK, &mask, NULL);
}

static GSubprocess *spawn(const char *const *argv, GSubprocessFlags flags)
{
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(flags | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_set_child_setup(launcher, reset_signals, NULL, NULL);
    return g_subprocess_launcher_spawnv(launcher, argv, NULL);
}

static GBytes *read_output(const char *const *argv, const char *input, size_t limit, GCancellable *cancel)
{
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE;
    if (input) flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    g_autoptr(GSubprocess) child = spawn(argv, flags);
    if (!child) return NULL;
    if (input) {
        GOutputStream *in = g_subprocess_get_stdin_pipe(child);
        if (!g_output_stream_write_all(in, input, strlen(input), NULL, cancel, NULL) ||
            !g_output_stream_close(in, cancel, NULL)) {
            g_subprocess_force_exit(child);
            return NULL;
        }
    }
    g_autoptr(GByteArray) output = g_byte_array_new();
    GInputStream *out = g_subprocess_get_stdout_pipe(child);
    unsigned char buffer[8192];
    gssize n;
    while ((n = g_input_stream_read(out, buffer, sizeof(buffer), cancel, NULL)) > 0) {
        if (output->len + (size_t)n > limit) break;
        g_byte_array_append(output, buffer, n);
    }
    if (n || !g_subprocess_wait_check(child, cancel, NULL)) {
        if (n || g_cancellable_is_cancelled(cancel)) g_subprocess_force_exit(child);
        return NULL;
    }
    return g_byte_array_free_to_bytes(g_steal_pointer(&output));
}

static bool is_image_preview(const char *preview)
{
    if (!g_str_has_prefix(preview, "[[ binary data ")) return false;
    const char *formats[] = {" png ", " jpeg ", " jpg ", " webp ", " gif ", " bmp "};
    for (size_t i = 0; i < G_N_ELEMENTS(formats); i++) {
        if (strstr(preview, formats[i])) return true;
    }
    return false;
}

static void *load_entries(void *data)
{
    struct clipboard *self = data;
    g_autoptr(GBytes) list = read_output((const char *[]){"cliphist", "list", NULL}, NULL, LIST_LIMIT, self->cancel);
    if (!list) return NULL;
    GPtrArray *entries = g_ptr_array_new_with_free_func(entry_free);
    gsize size;
    const char *line = g_bytes_get_data(list, &size);
    while (size && entries->len < MAX_ENTRIES) {
        const char *newline = memchr(line, '\n', size);
        size_t length = newline ? (size_t)(newline - line) : size;
        const char *tab = memchr(line, '\t', length);
        if (tab && tab > line && tab - line <= 20 && strspn(line, "0123456789") == (size_t)(tab - line)) {
            struct entry *entry = g_new0(struct entry, 1);
            entry->id = g_strndup(line, tab - line);
            // cliphist supplies a preview after the tab. Keep it on a single line.
            g_autofree char *preview = g_utf8_make_valid(tab + 1, MIN(line + length - tab - 1, 512));
            GString *label = g_string_new(NULL);
            for (const char *p = preview; *p; p = g_utf8_next_char(p)) {
                gunichar ch = g_utf8_get_char(p);
                g_string_append_unichar(label, g_unichar_isspace(ch) || g_unichar_iscntrl(ch) ? ' ' : ch);
            }
            entry->preview = g_string_free(label, FALSE);
            g_strstrip(entry->preview);
            entry->image = is_image_preview(entry->preview);
            g_ptr_array_add(entries, entry);
        }
        if (!newline) break;
        line = newline + 1;
        size -= length + 1;
    }
    return entries;
}

struct entry_request
{
    GCancellable *cancel;
    char id[21];
};

static struct entry_request *entry_request(const struct entry *entry, GCancellable *cancel)
{
    struct entry_request *request = g_new(struct entry_request, 1);
    request->cancel = cancel;
    g_strlcpy(request->id, entry->id, sizeof(request->id));
    return request;
}

static GBytes *decode(const struct entry_request *request, size_t limit)
{
    // cliphist accepts the numeric ID on stdin, without a trailing newline.
    return read_output((const char *[]){"cliphist", "decode", NULL}, request->id, limit, request->cancel);
}

static void *write_clipboard(GBytes *bytes, const char *format, GCancellable *cancel)
{
    if (g_cancellable_is_cancelled(cancel)) return NULL;
    // Do not leave an output pipe open in wl-copy's background clipboard owner.
    g_autoptr(GSubprocess) child = spawn((const char *[]){"wl-copy", "--type", format, NULL},
                                         G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
    if (!child) return NULL;
    if (!g_subprocess_communicate(child, bytes, cancel, NULL, NULL, NULL)) {
        g_subprocess_force_exit(child);
        return NULL;
    }
    return GINT_TO_POINTER(g_subprocess_get_successful(child));
}

static void *copy_entry(void *data)
{
    g_autofree struct entry_request *request = data;
    g_autoptr(GBytes) bytes = decode(request, CLIP_LIMIT);
    if (!bytes || g_cancellable_is_cancelled(request->cancel)) return NULL;
    gsize size;
    const unsigned char *content = g_bytes_get_data(bytes, &size);
    g_autofree char *type = size ? g_content_type_guess(NULL, content, MIN(size, 4096), NULL) : NULL;
    g_autofree char *mime = type ? g_content_type_get_mime_type(type) : NULL;
    const char *format = !size || (!memchr(content, 0, size) && g_utf8_validate((const char *)content, size, NULL))
                             ? "text/plain;charset=utf-8"
                             : "application/octet-stream";
    if (mime && g_str_has_prefix(mime, "image/")) format = mime;
    return write_clipboard(bytes, format, request->cancel);
}

struct text_request
{
    GCancellable *cancel;
    char text[];
};

static void *copy_text(void *data)
{
    g_autofree struct text_request *request = data;
    g_autoptr(GBytes) bytes = g_bytes_new_static(request->text, strlen(request->text));
    return write_clipboard(bytes, "text/plain;charset=utf-8", request->cancel);
}

static void *load_thumbnail(void *data)
{
    g_autofree struct entry_request *request = data;
    g_autoptr(GBytes) bytes = decode(request, THUMBNAIL_LIMIT);
    if (!bytes || g_cancellable_is_cancelled(request->cancel)) return NULL;
    gsize size;
    const unsigned char *content = g_bytes_get_data(bytes, &size);
    if (!size) return NULL;
    g_autofree char *type = g_content_type_guess(NULL, content, MIN(size, 4096), NULL);
    g_autofree char *mime = type ? g_content_type_get_mime_type(type) : NULL;
    const char *formats[] = {"image/png", "image/jpeg", "image/webp", "image/gif", "image/bmp"};
    for (size_t i = 0; mime && i < G_N_ELEMENTS(formats); i++) {
        if (!strcmp(mime, formats[i])) return image_load(content, size);
    }
    return NULL;
}

static void on_thumbnail_timeout(uint64_t, void *data)
{
    struct clipboard *self = data;
    if (self->thumbnail_cancel) g_cancellable_cancel(self->thumbnail_cancel);
}

static void on_thumbnail(void *data, void *result)
{
    struct clipboard *self = data;
    timer_stop(&self->thumbnail_timeout);
    g_clear_object(&self->thumbnail_cancel);
    if (self->thumbnail_discard) {
        self->thumbnail_discard = false;
        if (result) cairo_surface_destroy(result);
    } else {
        struct entry *entry = g_ptr_array_index(self->entries, self->thumbnail_index);
        entry->thumbnail_done = true;
        entry->thumbnail = result;
        entry->thumbnail_used = ++self->thumbnail_clock;
        if (result && ++self->thumbnail_count > MAX_THUMBNAILS) {
            struct entry *oldest = entry;
            for (guint i = 0; i < self->entries->len; i++) {
                struct entry *item = g_ptr_array_index(self->entries, i);
                if (item->thumbnail && item->thumbnail_used < oldest->thumbnail_used) oldest = item;
            }
            g_clear_pointer(&oldest->thumbnail, cairo_surface_destroy);
            oldest->thumbnail_done = false;
            self->thumbnail_count--;
        }
    }
    if (self->active) self->changed(self->data, false);
}

static void on_timeout(uint64_t, void *data)
{
    struct clipboard *self = data;
    if (self->cancel) g_cancellable_cancel(self->cancel);
}

static void finish(struct clipboard *self)
{
    timer_stop(&self->timeout);
    g_clear_object(&self->cancel);
}

static bool discard_result(struct clipboard *self)
{
    finish(self);
    if (!self->discard) return false;
    self->discard = false;
    if (self->active) clipboard_open(self);
    return true;
}

static void on_list(void *data, void *result)
{
    struct clipboard *self = data;
    if (discard_result(self)) {
        if (result) g_ptr_array_unref(result);
        return;
    }
    self->entries = result;
    self->status = !self->entries ? "Clipboard history unavailable" :
                   !self->entries->len ? "Clipboard history is empty" : NULL;
    self->changed(self->data, false);
}

static void on_copy(void *data, void *result)
{
    struct clipboard *self = data;
    if (discard_result(self)) return;
    self->status = result ? NULL : "Could not copy";
    self->changed(self->data, result != NULL);
}

void clipboard_init(struct clipboard *self, struct event *event, void (*changed)(void *, bool), void *data)
{
    *self = (struct clipboard){.event = event, .changed = changed, .data = data};
    timer_init(&self->timeout, event, on_timeout, self);
    timer_init(&self->thumbnail_timeout, event, on_thumbnail_timeout, self);
}

void clipboard_close(struct clipboard *self)
{
    self->active = false;
    if (self->cancel) {
        // Let the event loop drain the completion before reusing the subscriber.
        self->discard = true;
        g_cancellable_cancel(self->cancel);
        timer_stop(&self->timeout);
    }
    if (self->thumbnail_cancel) {
        self->thumbnail_discard = true;
        g_cancellable_cancel(self->thumbnail_cancel);
        timer_stop(&self->thumbnail_timeout);
    }
    g_clear_pointer(&self->entries, g_ptr_array_unref);
    self->thumbnail_count = 0;
    self->status = NULL;
}

void clipboard_destroy(struct clipboard *self)
{
    clipboard_close(self);
    void (*complete)(void *, void *) = self->job.complete;
    void *result = load_job_destroy(&self->job);
    if (complete == on_list && result) g_ptr_array_unref(result);
    finish(self);
    result = load_job_destroy(&self->thumbnail_job);
    if (result) cairo_surface_destroy(result);
    g_clear_object(&self->thumbnail_cancel);
    timer_destroy(&self->thumbnail_timeout);
    timer_destroy(&self->timeout);
}

void clipboard_open(struct clipboard *self)
{
    self->active = true;
    if (self->entries) return;
    self->status = "Loading clipboard history…";
    if (self->job.thread) return;
    self->cancel = g_cancellable_new();
    load_job_init(&self->job, self->event, load_entries, self, on_list, self);
    timer_start(&self->timeout, 4000, 0);
}

void clipboard_copy(struct clipboard *self, int index)
{
    if (self->job.thread || !self->entries || index < 0 || (guint)index >= self->entries->len) return;
    struct entry *entry = g_ptr_array_index(self->entries, index);
    self->status = "Copying…";
    self->cancel = g_cancellable_new();
    load_job_init(&self->job, self->event, copy_entry, entry_request(entry, self->cancel), on_copy, self);
    timer_start(&self->timeout, 6000, 0);
}

void clipboard_copy_text(struct clipboard *self, const char *text)
{
    if (self->job.thread) return;
    self->status = "Copying…";
    self->cancel = g_cancellable_new();
    size_t length = strlen(text) + 1;
    struct text_request *request = g_malloc(sizeof(*request) + length);
    request->cancel = self->cancel;
    memcpy(request->text, text, length);
    load_job_init(&self->job, self->event, copy_text, request, on_copy, self);
    timer_start(&self->timeout, 4000, 0);
}

const char *clipboard_preview(const struct clipboard *self, int index)
{
    const struct entry *entry = g_ptr_array_index(self->entries, index);
    return *entry->preview ? entry->preview : "(Empty preview)";
}

bool clipboard_is_image(const struct clipboard *self, int index)
{
    const struct entry *entry = g_ptr_array_index(self->entries, index);
    return entry->image;
}

cairo_surface_t *clipboard_thumbnail(struct clipboard *self, int index)
{
    struct entry *entry = g_ptr_array_index(self->entries, index);
    if (entry->thumbnail) {
        entry->thumbnail_used = ++self->thumbnail_clock;
    } else if (self->active && entry->image && !entry->thumbnail_done && !self->thumbnail_job.thread) {
        self->thumbnail_index = index;
        self->thumbnail_cancel = g_cancellable_new();
        load_job_init(&self->thumbnail_job, self->event, load_thumbnail, entry_request(entry, self->thumbnail_cancel),
                      on_thumbnail, self);
        timer_start(&self->thumbnail_timeout, 5000, 0);
    }
    return entry->thumbnail;
}
