#include "icon_theme.h"
#include "core/image.h"
#include <stdlib.h>
#include <string.h>

struct icon_directory
{
    char *path;
    int min, max;
};

struct icon_theme
{
    GPtrArray *bases, *pixmaps, *themes;
};

static void free_directory(void *data)
{
    struct icon_directory *directory = data;
    g_free(directory->path);
    g_free(directory);
}

static gboolean safe_relative(const char *path, gboolean single)
{
    return path && *path && !g_path_is_absolute(path) && !strstr(path, "..") && (!single || !strchr(path, '/'));
}

static void add_directories(struct icon_theme *theme, GPtrArray *dirs, GHashTable *seen, GKeyFile *file,
                            const char *name, const char *field)
{
    char *list = g_key_file_get_string(file, "Icon Theme", field, NULL);
    if (!list) return;
    gchar **parts = g_strsplit_set(list, ",;", -1);
    for (guint i = 0; parts[i]; i++) {
        const char *part = g_strstrip(parts[i]);
        if (!safe_relative(part, FALSE)) continue;
        int size = g_key_file_get_integer(file, part, "Size", NULL);
        int scale = g_key_file_get_integer(file, part, "Scale", NULL);
        if (size < 1 || size > 4096 || scale > 16) continue;
        if (scale < 1) scale = 1;
        int min = size, max = size;
        char *type = g_key_file_get_string(file, part, "Type", NULL);
        if (g_strcmp0(type, "Scalable") == 0) {
            int low = g_key_file_get_integer(file, part, "MinSize", NULL);
            int high = g_key_file_get_integer(file, part, "MaxSize", NULL);
            if (low > 0 && low <= size) min = low;
            if (high >= size && high <= 4096) max = high;
        } else if (!type || !strcmp(type, "Threshold")) {
            int threshold = g_key_file_has_key(file, part, "Threshold", NULL)
                                ? CLAMP(g_key_file_get_integer(file, part, "Threshold", NULL), 0, 4096)
                                : 2;
            min = MAX(1, size - threshold);
            max = size + threshold;
        }
        g_free(type);
        for (guint base = 0; base < theme->bases->len; base++) {
            char *path = g_build_filename(g_ptr_array_index(theme->bases, base), name, part, NULL);
            if (!g_hash_table_contains(seen, path) && g_file_test(path, G_FILE_TEST_IS_DIR)) {
                struct icon_directory *directory = g_new(struct icon_directory, 1);
                *directory = (struct icon_directory){.path = path, .min = min * scale, .max = max * scale};
                g_hash_table_add(seen, path);
                g_ptr_array_add(dirs, directory);
            } else {
                g_free(path);
            }
        }
    }
    g_strfreev(parts);
    g_free(list);
}

static void load_theme(struct icon_theme *theme, const char *name, GHashTable *loaded, int depth)
{
    if (depth > 16 || !safe_relative(name, TRUE) || g_hash_table_contains(loaded, name)) return;
    g_hash_table_add(loaded, g_strdup(name));
    GPtrArray *dirs = g_ptr_array_new_with_free_func(free_directory);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    char *inherits = NULL;
    for (guint i = 0; i < theme->bases->len; i++) {
        char *path = g_build_filename(g_ptr_array_index(theme->bases, i), name, "index.theme", NULL);
        GKeyFile *file = g_key_file_new();
        if (g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL)) {
            add_directories(theme, dirs, seen, file, name, "Directories");
            add_directories(theme, dirs, seen, file, name, "ScaledDirectories");
            if (!inherits) inherits = g_key_file_get_string(file, "Icon Theme", "Inherits", NULL);
        }
        g_key_file_unref(file);
        g_free(path);
    }
    g_hash_table_unref(seen);
    if (dirs->len)
        g_ptr_array_add(theme->themes, dirs);
    else
        g_ptr_array_unref(dirs);
    if (inherits) {
        gchar **names = g_strsplit_set(inherits, ",;", -1);
        for (guint i = 0; names[i]; i++) load_theme(theme, g_strstrip(names[i]), loaded, depth + 1);
        g_strfreev(names);
        g_free(inherits);
    }
}

static char *configured_theme(void)
{
    const char *env = g_getenv("XDG_ICON_THEME");
    if (safe_relative(env, TRUE)) return g_strdup(env);
    const char *settings[] = {"gtk-4.0", "gtk-3.0"};
    for (guint i = 0; i < G_N_ELEMENTS(settings); i++) {
        char *path = g_build_filename(g_get_user_config_dir(), settings[i], "settings.ini", NULL);
        GKeyFile *file = g_key_file_new();
        char *name = g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL)
                         ? g_key_file_get_string(file, "Settings", "gtk-icon-theme-name", NULL)
                         : NULL;
        g_key_file_unref(file);
        g_free(path);
        if (safe_relative(name, TRUE)) return name;
        g_free(name);
    }
    return g_strdup("Adwaita");
}

static void free_theme_dirs(void *data)
{
    g_ptr_array_unref(data);
}

struct icon_theme *icon_theme_create(const char *name)
{
    struct icon_theme *theme = g_new0(struct icon_theme, 1);
    theme->bases = g_ptr_array_new_with_free_func(g_free);
    theme->pixmaps = g_ptr_array_new_with_free_func(g_free);
    theme->themes = g_ptr_array_new_with_free_func(free_theme_dirs);
    g_ptr_array_add(theme->bases, g_build_filename(g_get_user_data_dir(), "icons", NULL));
    g_ptr_array_add(theme->bases, g_build_filename(g_get_home_dir(), ".icons", NULL));
    for (const char *const *dir = g_get_system_data_dirs(); *dir; dir++) {
        g_ptr_array_add(theme->bases, g_build_filename(*dir, "icons", NULL));
        g_ptr_array_add(theme->pixmaps, g_build_filename(*dir, "pixmaps", NULL));
    }
    g_ptr_array_add(theme->pixmaps, g_build_filename(g_get_user_data_dir(), "pixmaps", NULL));
    g_ptr_array_add(theme->pixmaps, g_strdup("/usr/share/pixmaps"));
    char *chosen = *name ? g_strdup(name) : configured_theme();
    GHashTable *loaded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    load_theme(theme, chosen, loaded, 0);
    load_theme(theme, "hicolor", loaded, 0);
    g_hash_table_unref(loaded);
    g_free(chosen);
    return theme;
}

void icon_theme_destroy(struct icon_theme *theme)
{
    if (!theme) return;
    g_ptr_array_unref(theme->themes);
    g_ptr_array_unref(theme->pixmaps);
    g_ptr_array_unref(theme->bases);
    g_free(theme);
}

static char *find_file(const char *directory, const char *name)
{
    const char *extensions[] = {".png", ".svg"};
    for (guint i = 0; i < G_N_ELEMENTS(extensions); i++) {
        char *filename =
            g_str_has_suffix(name, extensions[i]) ? g_strdup(name) : g_strconcat(name, extensions[i], NULL);
        char *path = g_build_filename(directory, filename, NULL);
        g_free(filename);
        if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) return path;
        g_free(path);
    }
    return NULL;
}

static char *find_icon(const struct icon_theme *theme, const char *name, int pixels)
{
    if (!safe_relative(name, TRUE)) return NULL;
    for (guint i = 0; i < theme->themes->len; i++) {
        const GPtrArray *dirs = g_ptr_array_index(theme->themes, i);
        int distance = G_MAXINT;
        char *best = NULL;
        for (guint j = 0; j < dirs->len; j++) {
            const struct icon_directory *directory = g_ptr_array_index(dirs, j);
            int delta = MAX(0, MAX(directory->min - pixels, pixels - directory->max));
            if (delta >= distance) continue;
            char *path = find_file(directory->path, name);
            if (!path) continue;
            g_free(best);
            best = path;
            distance = delta;
            if (!delta) break;
        }
        if (best) return best;
    }
    const GPtrArray *fallback[] = {theme->bases, theme->pixmaps};
    for (guint group = 0; group < G_N_ELEMENTS(fallback); group++) {
        for (guint i = 0; i < fallback[group]->len; i++) {
            char *path = find_file(g_ptr_array_index(fallback[group], i), name);
            if (path) return path;
        }
    }
    return NULL;
}

cairo_surface_t *icon_theme_load(const struct icon_theme *theme, GIcon *icon, int pixels)
{
    char *path = NULL;
    if (G_IS_FILE_ICON(icon)) {
        path = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)));
    } else if (G_IS_THEMED_ICON(icon)) {
        const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        for (guint i = 0; names[i] && !path; i++) path = find_icon(theme, names[i], pixels);
    }
    if (!path) return NULL;
    cairo_surface_t *image = image_load_file(path, pixels);
    g_free(path);
    return image;
}
