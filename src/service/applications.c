#include "applications.h"

#include <gio/gdesktopappinfo.h>
#include <string.h>

struct application
{
    GAppInfo *info;
    char *name, *sort_key, *group;
    GPtrArray *fields;
    guint64 count;
    gint64 last;
    int rank, pixels;
    cairo_surface_t *icon;
};

static void free_app(void *data)
{
    struct application *app = data;
    g_object_unref(app->info);
    g_free(app->name);
    g_free(app->sort_key);
    g_free(app->group);
    g_ptr_array_unref(app->fields);
    if (app->icon) cairo_surface_destroy(app->icon);
    g_free(app);
}

static char *fold(const char *text)
{
    g_autofree char *normalized = g_utf8_normalize(text, -1, G_NORMALIZE_ALL_COMPOSE);
    return g_utf8_casefold(normalized, -1);
}

static void add_field(struct application *app, const char *field)
{
    if (field && *field) g_ptr_array_add(app->fields, fold(field));
}

static struct application *new_app(GAppInfo *info, GKeyFile *history)
{
    struct application *app = g_new0(struct application, 1);
    app->info = g_object_ref(info);
    app->name = fold(g_app_info_get_name(info));
    app->sort_key = g_utf8_collate_key(app->name, -1);
    const char *id = g_app_info_get_id(info);
    g_autofree char *encoded = g_uri_escape_string(id, NULL, FALSE);
    app->group = g_strconcat("App ", encoded, NULL);
    app->count = g_key_file_get_uint64(history, app->group, "Count", NULL);
    app->last = g_key_file_get_int64(history, app->group, "LastLaunch", NULL);
    app->fields = g_ptr_array_new_with_free_func(g_free);
    add_field(app, id);
    GDesktopAppInfo *entry = G_DESKTOP_APP_INFO(info);
    add_field(app, g_desktop_app_info_get_generic_name(entry));
    const char *exe = g_app_info_get_executable(info);
    if (exe) {
        g_autofree char *base = g_path_get_basename(exe);
        add_field(app, base);
    }
    const char *const *keywords = g_desktop_app_info_get_keywords(entry);
    for (int i = 0; keywords && keywords[i]; i++) add_field(app, keywords[i]);
    return app;
}

static bool subsequence(const char *query, const char *text)
{
    for (; *text; text = g_utf8_next_char(text)) {
        if (g_utf8_get_char(query) != g_utf8_get_char(text)) continue;
        query = g_utf8_next_char(query);
        if (!*query) return true;
    }
    return false;
}

static int rank(const struct application *app, const char *query)
{
    if (!*query || !strcmp(app->name, query)) return 5;
    if (g_str_has_prefix(app->name, query)) return 4;
    if (strstr(app->name, query)) return 3;
    bool fuzzy = subsequence(query, app->name);
    for (guint i = 0; i < app->fields->len; i++) {
        const char *field = app->fields->pdata[i];
        if (strstr(field, query)) return 2;
        if (!fuzzy) fuzzy = subsequence(query, field);
    }
    return fuzzy;
}

static int compare(const void *a, const void *b)
{
    const struct application *x = *(struct application *const *)a, *y = *(struct application *const *)b;
    if (x->rank != y->rank) return y->rank - x->rank;
    if (x->count != y->count) return x->count > y->count ? -1 : 1;
    if (x->last != y->last) return x->last > y->last ? -1 : 1;
    int order = strcmp(x->sort_key, y->sort_key);
    return order ? order : strcmp(x->group, y->group);
}

void applications_init(struct applications *self)
{
    *self = (struct applications){
        .entries = g_ptr_array_new_with_free_func(free_app),
        .matches = g_ptr_array_new(),
        .history = g_key_file_new(),
        .path = g_build_filename(g_get_user_state_dir(), "lishell", "launcher", NULL),
    };
    g_key_file_load_from_file(self->history, self->path, G_KEY_FILE_NONE, NULL);
}

void applications_update(struct applications *self)
{
    g_ptr_array_set_size(self->matches, 0);
    g_ptr_array_set_size(self->entries, 0);
    GList *entries = g_app_info_get_all();
    for (GList *it = entries; it; it = it->next) {
        GAppInfo *info = it->data;
        if (!G_IS_DESKTOP_APP_INFO(info) || !g_app_info_get_id(info) || !g_app_info_should_show(info) ||
            g_desktop_app_info_get_is_hidden(G_DESKTOP_APP_INFO(info)))
            continue;
        g_ptr_array_add(self->entries, new_app(info, self->history));
    }
    g_list_free_full(entries, g_object_unref);
    if (!self->theme) self->theme = icon_theme_create("");
}

void applications_destroy(struct applications *self)
{
    if (self->theme) icon_theme_destroy(self->theme);
    g_ptr_array_unref(self->matches);
    g_ptr_array_unref(self->entries);
    g_key_file_unref(self->history);
    g_free(self->path);
    *self = (struct applications){0};
}

void applications_search(struct applications *self, const char *text)
{
    g_autofree char *query = fold(text);
    g_strstrip(query);
    g_ptr_array_set_size(self->matches, 0);
    for (guint i = 0; i < self->entries->len; i++) {
        struct application *app = self->entries->pdata[i];
        app->rank = rank(app, query);
        if (app->rank) g_ptr_array_add(self->matches, app);
    }
    g_ptr_array_sort(self->matches, compare);
}

int applications_get_count(const struct applications *self)
{
    return self->matches->len;
}

const char *applications_get_name(const struct applications *self, int index)
{
    struct application *app = self->matches->pdata[index];
    return g_app_info_get_name(app->info);
}

cairo_surface_t *applications_get_icon(struct applications *self, int index, int pixels)
{
    struct application *app = self->matches->pdata[index];
    if (app->pixels != pixels) {
        if (app->icon) cairo_surface_destroy(app->icon);
        app->icon = icon_theme_load(self->theme, g_app_info_get_icon(app->info), pixels);
        app->pixels = pixels;
    }
    return app->icon;
}

bool applications_launch(struct applications *self, int index)
{
    struct application *app = self->matches->pdata[index];
    if (!g_app_info_launch(app->info, NULL, NULL, NULL)) return false;
    g_key_file_set_integer(self->history, "Launcher", "Version", 1);
    g_key_file_set_uint64(self->history, app->group, "Count", ++app->count);
    g_key_file_set_int64(self->history, app->group, "LastLaunch", g_get_real_time());
    g_autofree char *dir = g_path_get_dirname(self->path);
    g_mkdir_with_parents(dir, 0700);
    g_key_file_save_to_file(self->history, self->path, NULL);
    return true;
}
