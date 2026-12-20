#include "wallpaper.h"
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <json-c/json.h>
#include <string.h>
#include <sys/stat.h>

int wallpaper_count(const struct wallpaper_store *store)
{
    return (int)store->paths->len;
}

const char *wallpaper_path(const struct wallpaper_store *store, int index)
{
    if (index < 0 || index >= wallpaper_count(store)) return NULL;
    return g_ptr_array_index(store->paths, index);
}

int wallpaper_current(const struct wallpaper_store *store)
{
    if (!store->current) return -1;
    for (int i = 0; i < wallpaper_count(store); i++) {
        if (!strcmp(store->current, wallpaper_path(store, i))) return i;
    }
    return -1;
}

static bool run_awww(char **args, char **output)
{
    int status;
    gboolean started = g_spawn_sync(NULL, args, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                                    output, NULL, &status, NULL);
    return started && g_spawn_check_wait_status(status, NULL);
}

GHashTable *wallpaper_query_outputs(void)
{
    char *args[] = {"awww", "query", "-j", NULL};
    char *output = NULL;
    bool success = run_awww(args, &output);
    struct json_object *root = success && output ? json_tokener_parse(output) : NULL;
    g_free(output);
    GHashTable *paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    if (json_object_is_type(root, json_type_object)) {
        json_object_object_foreach(root, key, outputs)
        {
            (void)key;
            if (!json_object_is_type(outputs, json_type_array)) continue;
            for (size_t i = 0; i < json_object_array_length(outputs); i++) {
                struct json_object *item = json_object_array_get_idx(outputs, i);
                struct json_object *name_obj;
                if (!json_object_is_type(item, json_type_object) || !json_object_object_get_ex(item, "name", &name_obj))
                    continue;
                const char *name = json_object_get_string(name_obj);
                if (!name) continue;
                struct json_object *displaying;
                if (!json_object_object_get_ex(item, "displaying", &displaying) ||
                    !json_object_is_type(displaying, json_type_object))
                    continue;
                struct json_object *image;
                if (!json_object_object_get_ex(displaying, "image", &image)) continue;
                if (!json_object_is_type(image, json_type_string)) continue;
                g_hash_table_replace(paths, g_strdup(name), g_strdup(json_object_get_string(image)));
            }
        }
    }
    json_object_put(root);
    return paths;
}

static void *query_current(void *)
{
    g_autoptr(GHashTable) paths = wallpaper_query_outputs();
    GHashTableIter iter;
    g_hash_table_iter_init(&iter, paths);
    void *name, *path;
    const char *best = NULL, *current = NULL;
    while (g_hash_table_iter_next(&iter, &name, &path)) {
        if (!best || strcmp(name, best) < 0) {
            best = name;
            current = path;
        }
    }
    return g_strdup(current);
}

static int compare_paths(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void *scan_directory(void *)
{
    GPtrArray *paths = NULL;
    char *folder = g_build_filename(g_get_home_dir(), "Pictures", "Wallpaper", NULL);
    GDir *directory = g_dir_open(folder, 0, NULL);
    if (directory) {
        paths = g_ptr_array_new_with_free_func(g_free);
        const char *name;
        while ((name = g_dir_read_name(directory))) {
            const char *ext = strrchr(name, '.');
            if (!ext || (g_ascii_strcasecmp(ext, ".jpg") && g_ascii_strcasecmp(ext, ".jpeg") &&
                         g_ascii_strcasecmp(ext, ".png") && g_ascii_strcasecmp(ext, ".webp")))
                continue;
            char *path = g_build_filename(folder, name, NULL);
            struct stat info;
            int status = lstat(path, &info);
            if (status == 0 && S_ISREG(info.st_mode))
                g_ptr_array_add(paths, path);
            else
                g_free(path);
        }
        g_dir_close(directory);
        g_ptr_array_sort(paths, compare_paths);
    }
    g_free(folder);
    return paths;
}

static void on_current(void *data, void *result)
{
    struct wallpaper_store *store = data;
    if (store->ignore_query) {
        g_free(result);
        return;
    }
    g_free(store->current);
    store->current = result;
    store->changed(store->data, WALLPAPER_CURRENT);
}

static void filter_paths(struct wallpaper_store *store)
{
    store->center = -1;
    g_ptr_array_set_size(store->paths, 0);
    if (!store->catalog) return;
    for (guint i = 0; i < store->catalog->len; i++) {
        char *path = g_ptr_array_index(store->catalog, i);
        char *name = g_filename_display_basename(path);
        char *folded = g_utf8_casefold(name, -1);
        if (strstr(folded, store->query_text)) g_ptr_array_add(store->paths, path);
        g_free(folded);
        g_free(name);
    }
}

void wallpaper_store_set_query(struct wallpaper_store *store, const char *query)
{
    g_free(store->query_text);
    store->query_text = g_utf8_casefold(query, -1);
    filter_paths(store);
}

static void on_scan(void *data, void *result)
{
    struct wallpaper_store *store = data;
    g_clear_pointer(&store->catalog, g_ptr_array_unref);
    store->catalog = result;
    filter_paths(store);
    store->error = store->catalog ? NULL : "Wallpaper directory unavailable";
    store->changed(store->data, WALLPAPER_SCANNED);
}

void wallpaper_store_init(struct wallpaper_store *store, struct event *event,
                          void (*changed)(void *, enum wallpaper_change), void *data)
{
    *store = (struct wallpaper_store){.event = event,
                                      .center = -1,
                                      .changed = changed,
                                      .data = data,
                                      .paths = g_ptr_array_new(),
                                      .query_text = g_strdup("")};
}

void wallpaper_store_update(struct wallpaper_store *store)
{
    if (store->scan.thread || store->apply.thread) return;
    store->error = NULL;
    load_job_init(&store->scan, store->event, scan_directory, NULL, on_scan, store);
    if (!store->query.thread) {
        store->ignore_query = false;
        load_job_init(&store->query, store->event, query_current, NULL, on_current, store);
    }
}

static void free_preview(struct wallpaper_preview *preview)
{
    if (!preview) return;
    if (preview->image) cairo_surface_destroy(preview->image);
    g_free(preview->path);
    g_free(preview);
}

static void *decode_thumbnail(void *data)
{
    struct wallpaper_preview *preview = data;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(preview->path, 320, 320, TRUE, NULL);
    if (!pixbuf) return preview;
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    int channels = gdk_pixbuf_get_n_channels(pixbuf);
    preview->image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    unsigned char *pixels = cairo_image_surface_get_data(preview->image);
    for (int y = 0; y < height; y++) {
        const guchar *src = gdk_pixbuf_read_pixels(pixbuf) + y * gdk_pixbuf_get_rowstride(pixbuf);
        uint32_t *dst = (uint32_t *)(pixels + y * cairo_image_surface_get_stride(preview->image));
        for (int x = 0; x < width; x++, src += channels) {
            uint32_t a = channels == 4 ? src[3] : 255;
            uint32_t r = (src[0] * a + 127) / 255;
            uint32_t g = (src[1] * a + 127) / 255;
            uint32_t b = (src[2] * a + 127) / 255;
            dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(preview->image);
    g_object_unref(pixbuf);
    return preview;
}

static struct wallpaper_preview *find_preview(const struct wallpaper_store *store, int index)
{
    const char *path = wallpaper_path(store, index);
    if (!path) return NULL;
    for (size_t i = 0; i < G_N_ELEMENTS(store->cache); i++) {
        struct wallpaper_preview *entry = store->cache[i];
        if (entry && !strcmp(entry->path, path)) return entry;
    }
    return NULL;
}

const struct wallpaper_preview *wallpaper_preview(const struct wallpaper_store *store, int index)
{
    return find_preview(store, index);
}

static void on_preview(void *data, void *result)
{
    struct wallpaper_store *store = data;
    struct wallpaper_preview *preview = result;
    size_t slot = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(store->cache); i++) {
        if (!store->cache[i]) {
            slot = i;
            break;
        }
        if (store->cache[i]->used < store->cache[slot]->used) slot = i;
    }
    free_preview(store->cache[slot]);
    preview->used = ++store->sequence;
    store->cache[slot] = preview;
    if (store->center < 0) return;
    store->changed(store->data, WALLPAPER_PREVIEW);
    wallpaper_prepare(store, store->center);
}

void wallpaper_prepare(struct wallpaper_store *store, int center)
{
    store->center = center;
    int count = wallpaper_count(store);
    if (center < 0 || !count || store->decode.thread) return;

    // Re-evaluate priorities after each decode so a fast drag cannot build a stale queue.
    const char *missing = NULL;
    for (int i = 0; i < MIN(count, 7); i++) {
        int distance = (i + 1) / 2;
        int offset = i % 2 ? -distance : distance;
        int index = ((int64_t)center + offset + count) % count;
        struct wallpaper_preview *entry = find_preview(store, index);
        if (entry)
            entry->used = ++store->sequence;
        else if (!missing)
            missing = wallpaper_path(store, index);
    }
    if (!missing) return;
    struct wallpaper_preview *preview = g_new0(struct wallpaper_preview, 1);
    preview->path = g_strdup(missing);
    load_job_init(&store->decode, store->event, decode_thumbnail, preview, on_preview, store);
}

static void *apply_image(void *data)
{
    char *path = data;
    char *args[] = {"awww",
                    "img",
                    path,
                    "--transition-type",
                    "any",
                    "--transition-duration",
                    "3",
                    "--transition-fps",
                    "60",
                    "--transition-bezier",
                    ".43,1.19,1,.4",
                    NULL};
    if (run_awww(args, NULL)) return path;
    g_free(path);
    return NULL;
}

static void on_apply(void *data, void *result)
{
    struct wallpaper_store *store = data;
    if (result) {
        g_free(store->current);
        store->current = result;
        store->ignore_query = true;
        store->changed(store->data, WALLPAPER_APPLIED);
    } else {
        store->error = "Could not apply wallpaper";
        store->changed(store->data, WALLPAPER_ERROR);
    }
}

void wallpaper_store_apply(struct wallpaper_store *store, int index)
{
    const char *path = wallpaper_path(store, index);
    if (!path || store->apply.thread) return;
    const struct wallpaper_preview *preview = find_preview(store, index);
    if (preview && !preview->image) {
        store->error = "Invalid wallpaper image";
        return;
    }
    store->error = NULL;
    char *copy = g_strdup(path);
    load_job_init(&store->apply, store->event, apply_image, copy, on_apply, store);
}

void wallpaper_store_destroy(struct wallpaper_store *store)
{
    GPtrArray *paths = load_job_destroy(&store->scan);
    if (paths) g_ptr_array_unref(paths);
    g_free(load_job_destroy(&store->query));
    free_preview(load_job_destroy(&store->decode));
    g_free(load_job_destroy(&store->apply));
    for (size_t i = 0; i < G_N_ELEMENTS(store->cache); i++) free_preview(store->cache[i]);
    g_ptr_array_unref(store->paths);
    g_clear_pointer(&store->catalog, g_ptr_array_unref);
    g_free(store->query_text);
    g_free(store->current);
    *store = (struct wallpaper_store){0};
}
