#include "music.h"

#include <mpd/client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MUSIC_HOST "127.0.0.1"
#define MUSIC_PORT 6600
#define MUSIC_TIMEOUT 1000
#define MUSIC_COVER_CHUNK 8192
#define MUSIC_COVER_LIMIT (8 * 1024 * 1024)

struct music
{
    struct mpd_connection *command;
    struct mpd_connection *idle;
    struct music_info info;
    bool ready;
};

static struct music music;

/* Playback State */

static bool check_connection(struct mpd_connection *connection)
{
    if (!connection) return false;

    if (mpd_connection_get_error(connection) == MPD_ERROR_SUCCESS) return true;

    fprintf(stderr, "[music] %s\n", mpd_connection_get_error_message(connection));
    return false;
}

void music_strip_extension(char *title)
{
    static const char *const extensions[] = {"mp3", "flac", "ogg",  "opus", "wav", "m4a", "aac",
                                             "wma", "alac", "aiff", "ape",  "wv",  "oga", "mpc"};
    char *dot = strrchr(title, '.');
    if (!dot || dot == title) return;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        if (strcasecmp(dot + 1, extensions[i]) == 0) {
            *dot = '\0';
            return;
        }
    }
}

static void read_song(struct music_info *info, const struct mpd_song *song)
{
    const char *uri = mpd_song_get_uri(song);
    const char *title = mpd_song_get_tag(song, MPD_TAG_TITLE, 0);

    if ((!title || !*title) && uri) {
        const char *slash = strrchr(uri, '/');
        title = slash ? slash + 1 : uri;
    }

    snprintf(info->title, sizeof(info->title), "%s", title ? title : "");
    music_strip_extension(info->title);
    snprintf(info->uri, sizeof(info->uri), "%s", uri ? uri : "");
}

static struct mpd_status *read_status(void)
{
    struct mpd_status *status = mpd_run_status(music.command);
    if (status) return status;

    // MPD may expire the command socket while the idle subscription stays alive.
    // Retry only the read, never a playback command that may already have run.
    enum mpd_error error = mpd_connection_get_error(music.command);
    if (music.ready && (error == MPD_ERROR_CLOSED || error == MPD_ERROR_SYSTEM || error == MPD_ERROR_TIMEOUT)) {
        mpd_connection_free(music.command);
        music.command = mpd_connection_new(MUSIC_HOST, MUSIC_PORT, MUSIC_TIMEOUT);
        if (music.command && mpd_connection_get_error(music.command) == MPD_ERROR_SUCCESS) {
            status = mpd_run_status(music.command);
            if (status) return status;
        }
    }
    check_connection(music.command);
    music.ready = false;
    return NULL;
}

static bool music_refresh(void)
{
    struct mpd_status *status = read_status();
    if (!status) return false;

    struct music_info info = {.song_id = mpd_status_get_song_id(status), .library_version = music.info.library_version};

    switch (mpd_status_get_state(status)) {
    case MPD_STATE_PLAY:
        info.state = MUSIC_PLAYING;
        break;
    case MPD_STATE_PAUSE:
        info.state = MUSIC_PAUSED;
        break;
    default:
        info.state = MUSIC_STOPPED;
        break;
    }
    info.can_next = info.state != MUSIC_STOPPED && mpd_status_get_next_song_pos(status) >= 0;
    mpd_status_free(status);

    struct mpd_song *song = mpd_run_current_song(music.command);
    if (song) {
        read_song(&info, song);
        mpd_song_free(song);
    }
    if (!check_connection(music.command)) {
        music.ready = false;
        return false;
    }

    music.info = info;
    music.ready = true;

    return true;
}

/* Idle Connection */

static bool music_idle(void)
{
    return mpd_send_idle_mask(music.idle, MPD_IDLE_PLAYER | MPD_IDLE_OPTIONS | MPD_IDLE_QUEUE | MPD_IDLE_DATABASE);
}

int music_idle_fd(void)
{
    return music.idle ? mpd_connection_get_fd(music.idle) : -1;
}

void music_update(void)
{
    if (!music.ready) return;
    enum mpd_idle events = mpd_recv_idle(music.idle, false);
    if (events & MPD_IDLE_DATABASE) music.info.library_version++;
    music.ready = check_connection(music.idle) && music_idle() && music_refresh();
}

/* Public API */

void music_init(void)
{
    music.command = mpd_connection_new(MUSIC_HOST, MUSIC_PORT, MUSIC_TIMEOUT);
    if (!check_connection(music.command)) return;
    music.idle = mpd_connection_new(MUSIC_HOST, MUSIC_PORT, MUSIC_TIMEOUT);
    music.ready = check_connection(music.idle) && music_idle() && music_refresh();
}

void music_destroy(void)
{
    if (music.idle) mpd_connection_free(music.idle);
    if (music.command) mpd_connection_free(music.command);

    music = (struct music){0};
}

bool music_is_ready(void)
{
    return music.ready;
}

const struct music_info *music_get_info(void)
{
    return &music.info;
}

/* Album Cover */

static size_t cover_size_field(struct mpd_connection *connection, const char *name)
{
    struct mpd_pair *pair = mpd_recv_pair_named(connection, name);
    if (!pair) return 0;

    char *end;
    unsigned long value = strtoul(pair->value, &end, 10);
    bool valid = *end == '\0' && value <= MUSIC_COVER_LIMIT;
    mpd_return_pair(connection, pair);
    return valid ? value : 0;
}

static uint8_t *music_read_cover(const char *uri, size_t *size, bool embedded)
{
    /* A missing picture can leave an MPD connection in an error state. */
    struct mpd_connection *connection = mpd_connection_new(MUSIC_HOST, MUSIC_PORT, MUSIC_TIMEOUT);
    if (!connection) return NULL;

    uint8_t *buffer = NULL;
    size_t total = 0, offset = 0;
    bool ok = check_connection(connection) && mpd_run_binarylimit(connection, MUSIC_COVER_CHUNK);

    while (ok) {
        bool sent = embedded ? mpd_send_readpicture(connection, uri, (unsigned)offset)
                             : mpd_send_albumart(connection, uri, (unsigned)offset);
        if (!sent) break;

        /* MPD reports both the full image size and the next chunk size. */
        size_t length = cover_size_field(connection, "size");
        if (!length || (buffer && length != total)) break;

        if (!buffer) {
            total = length;
            buffer = malloc(total);
            if (!buffer) break;
        }

        size_t chunk = cover_size_field(connection, "binary");
        if (!chunk || chunk > MUSIC_COVER_CHUNK || chunk > total - offset) break;
        if (!mpd_recv_binary(connection, buffer + offset, chunk) || !mpd_response_finish(connection)) break;

        offset += chunk;
        if (offset == total) {
            *size = total;
            mpd_connection_free(connection);
            return buffer;
        }
    }

    mpd_connection_free(connection);
    free(buffer);
    return NULL;
}

uint8_t *music_get_cover(size_t *size)
{
    if (!size) return NULL;

    *size = 0;
    if (!music.ready || !music.info.uri[0]) return NULL;

    uint8_t *data = music_read_cover(music.info.uri, size, true);
    return data ? data : music_read_cover(music.info.uri, size, false);
}

/* Playback Control */

static bool command_result(bool success)
{
    if (success) return true;

    /* A rejected command must not block subsequent commands or refreshes. */
    check_connection(music.command);
    if (!mpd_connection_clear_error(music.command)) music.ready = false;
    return false;
}

/* Library */

bool music_list_library(void (*add_song)(void *data, const char *uri), void *data)
{
    if (!music.ready || !add_song) return false;

    struct mpd_connection *connection = mpd_connection_new(MUSIC_HOST, MUSIC_PORT, MUSIC_TIMEOUT);
    if (!connection) return false;

    bool ok = check_connection(connection) && mpd_send_list_all(connection, NULL);
    if (ok) {
        struct mpd_pair *file;
        while ((file = mpd_recv_pair_named(connection, "file"))) {
            add_song(data, file->value);
            mpd_return_pair(connection, file);
        }
        ok = mpd_response_finish(connection);
    }
    mpd_connection_free(connection);
    return ok;
}

bool music_play_uri(const char *uri)
{
    if (!music.ready || !uri || !*uri) return false;

    /* Reuse an existing queue entry instead of adding duplicates. */
    struct mpd_connection *connection = music.command;
    if (!mpd_search_queue_songs(connection, true)) return command_result(false);
    if (!mpd_search_add_uri_constraint(connection, MPD_OPERATOR_DEFAULT, uri)) {
        mpd_search_cancel(connection);
        return command_result(false);
    }
    if (!mpd_search_commit(connection)) return command_result(false);

    struct mpd_song *song = mpd_recv_song(connection);
    int id = -1;
    if (song) {
        id = mpd_song_get_id(song);
        mpd_song_free(song);
    }
    if (!mpd_response_finish(connection)) return command_result(false);
    if (id < 0) id = mpd_run_add_id(connection, uri);
    return command_result(id >= 0 && mpd_run_play_id(connection, (unsigned)id));
}

bool music_play_pause(void)
{
    if (!music.ready) return false;
    if (music.info.state == MUSIC_STOPPED) return command_result(mpd_run_play(music.command));

    return command_result(mpd_run_pause(music.command, music.info.state == MUSIC_PLAYING));
}

bool music_next(void)
{
    // Several clicks can be queued before the idle notification is processed.
    if (!music.ready || !music_refresh() || !music.info.can_next) return false;
    return command_result(mpd_run_next(music.command));
}

bool music_previous(void)
{
    if (!music.ready || !music_refresh() || music.info.state == MUSIC_STOPPED) return false;
    return command_result(mpd_run_previous(music.command));
}
