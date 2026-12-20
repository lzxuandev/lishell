#include "playback.h"
#include "core/image.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

struct request
{
    enum playback_action action;
    char *uri;
    int idle_fd;
    struct music_info info;
    bool replace_cover;
    cairo_surface_t *cover;
    GPtrArray *songs;
};

static void free_request(void *data)
{
    struct request *request = data;
    if (request->cover) cairo_surface_destroy(request->cover);
    if (request->songs) g_ptr_array_unref(request->songs);
    g_free(request->uri);
    g_free(request);
}

static void free_song(void *data)
{
    struct playback_song *song = data;
    g_free(song->search_title);
    g_free(song->title);
    g_free(song->uri);
    g_free(song);
}

static void add_song(void *data, const char *uri)
{
    struct playback_song *song = g_new(struct playback_song, 1);
    const char *slash = strrchr(uri, '/');
    song->uri = g_strdup(uri);
    song->title = g_utf8_make_valid(slash ? slash + 1 : uri, -1);
    music_strip_extension(song->title);
    song->search_title = g_utf8_casefold(song->title, -1);
    g_ptr_array_add(data, song);
}

struct random_pick
{
    const char *current;
    char *uri;
    int count;
};

static void sample_song(void *data, const char *uri)
{
    struct random_pick *pick = data;
    // Sample the library in one pass, avoiding the current song when possible.
    if (!strcmp(uri, pick->current)) {
        if (!pick->uri) pick->uri = g_strdup(uri);
        return;
    }
    if (g_random_int_range(0, ++pick->count) == 0) {
        g_free(pick->uri);
        pick->uri = g_strdup(uri);
    }
}

/* Only this serialized worker touches the blocking MPD connections. */
static void execute(void *data, void *context)
{
    struct request *request = data;
    struct playback *player = context;
    struct music_info previous = *music_get_info();
    switch (request->action) {
    case PLAYBACK_CONNECT:
        music_destroy();
        music_init();
        break;
    case PLAYBACK_REFRESH:
        music_update();
        break;
    case PLAYBACK_PREVIOUS:
        music_previous();
        break;
    case PLAYBACK_TOGGLE:
        music_play_pause();
        break;
    case PLAYBACK_NEXT:
        music_next();
        break;
    case PLAYBACK_LIBRARY:
        request->songs = g_ptr_array_new_with_free_func(free_song);
        music_list_library(add_song, request->songs);
        break;
    case PLAYBACK_SELECT:
        music_play_uri(request->uri);
        break;
    case PLAYBACK_RANDOM: {
        struct random_pick pick = {.current = previous.uri};
        if (music_list_library(sample_song, &pick) && pick.uri) music_play_uri(pick.uri);
        g_free(pick.uri);
        break;
    }
    }

    request->idle_fd = music_is_ready() ? music_idle_fd() : -1;
    request->info = *music_get_info();
    request->replace_cover = request->action == PLAYBACK_CONNECT || strcmp(previous.uri, request->info.uri) != 0;
    if (request->replace_cover && request->idle_fd >= 0) {
        size_t size;
        uint8_t *bytes = music_get_cover(&size);
        if (bytes) request->cover = image_load(bytes, size);
        free(bytes);
    }
    g_async_queue_push(player->results, request);
    int status;
    do {
        status = eventfd_write(player->completion.fd, 1);
    } while (status < 0 && errno == EINTR);
}

static void on_idle(uint32_t, void *data)
{
    struct playback *player = data;
    if (player->ready) playback_request(player, PLAYBACK_REFRESH, NULL);
}

static void on_reconnect(uint64_t, void *data)
{
    playback_request(data, PLAYBACK_CONNECT, NULL);
}

static void apply_result(struct playback *player, struct request *request)
{
    player->pending--;
    if (request->idle_fd < 0) {
        if (player->idle.fd >= 0) event_remove(player->event, &player->idle);
        player->idle.fd = -1;
        player->ready = false;
    } else if (request->action == PLAYBACK_CONNECT || request->action == PLAYBACK_REFRESH) {
        uint32_t mask = EPOLLIN | EPOLLONESHOT;
        bool registered = player->idle.fd >= 0;
        player->idle.fd = request->idle_fd;
        if (registered)
            event_modify(player->event, &player->idle, mask);
        else
            event_add(player->event, &player->idle, mask);
        player->ready = true;
    }
    // Wait for queued work to drain. A failed connection attempt must not retry itself.
    if (!player->ready && !player->pending && request->action != PLAYBACK_CONNECT) {
        timer_start(&player->reconnect_timer, 1000, 0);
    }
    player->info = request->info;
    if (request->replace_cover) {
        if (player->cover) cairo_surface_destroy(player->cover);
        player->cover = request->cover;
        request->cover = NULL;
    }
    if (request->songs) {
        player->loading = false;
        if (player->songs) g_ptr_array_unref(player->songs);
        player->songs = request->songs;
        request->songs = NULL;
    }
}

static void on_completion(uint32_t, void *data)
{
    playback_update(data);
}

void playback_update(struct playback *player)
{
    bool was_ready = player->ready;
    struct music_info previous = player->info;
    eventfd_t count = 0;
    eventfd_read(player->completion.fd, &count);
    for (eventfd_t i = 0; i < count; i++) {
        struct request *request = g_async_queue_pop(player->results);
        apply_result(player, request);
        free_request(request);
    }
    const struct music_info *current = &player->info;
    bool track_changed = was_ready && player->ready && current->title[0] &&
                         (previous.song_id != current->song_id || strcmp(previous.uri, current->uri) != 0 ||
                          strcmp(previous.title, current->title) != 0);
    player->on_changed(player->data, track_changed);
}

void playback_request(struct playback *player, enum playback_action action, const char *uri)
{
    if (action == PLAYBACK_CONNECT) {
        if (player->ready || player->pending) return;
        timer_stop(&player->reconnect_timer);
    } else if (!player->ready) {
        return;
    }
    if (action == PLAYBACK_LIBRARY && player->loading) return;
    if (player->pending >= 8 && action != PLAYBACK_REFRESH) return;
    struct request *request = g_new0(struct request, 1);
    request->action = action;
    request->uri = g_strdup(uri);
    player->pending++;
    if (action == PLAYBACK_LIBRARY) player->loading = true;
    g_thread_pool_push(player->worker, request, NULL);
}

void playback_init(struct playback *player, struct event *event, void (*changed)(void *, bool), void *data)
{
    *player = (struct playback){.event = event, .on_changed = changed, .data = data};
    int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    player->completion = (struct event_subscriber){.fd = fd, .callback = on_completion, .data = player};
    player->idle = (struct event_subscriber){.fd = -1, .callback = on_idle, .data = player};
    event_add(event, &player->completion, EPOLLIN);
    timer_init(&player->reconnect_timer, event, on_reconnect, player);
    player->results = g_async_queue_new_full(free_request);
    player->worker = g_thread_pool_new_full(execute, player, free_request, 1, true, NULL);
    playback_request(player, PLAYBACK_CONNECT, NULL);
}

void playback_destroy(struct playback *player)
{
    if (player->idle.fd >= 0) event_remove(player->event, &player->idle);
    event_remove(player->event, &player->completion);
    timer_destroy(&player->reconnect_timer);
    g_thread_pool_free(player->worker, true, true);
    music_destroy();
    g_async_queue_unref(player->results);
    close(player->completion.fd);
    if (player->cover) cairo_surface_destroy(player->cover);
    if (player->songs) g_ptr_array_unref(player->songs);
    *player = (struct playback){0};
}
