#ifndef SERVICE_MUSIC_H
#define SERVICE_MUSIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum music_state
{
    MUSIC_STOPPED,
    MUSIC_PAUSED,
    MUSIC_PLAYING
};

struct music_info
{
    char title[256];
    char uri[4096];
    unsigned song_id;
    unsigned library_version;
    enum music_state state;
    bool can_next;
};

/* Synchronous MPD client, owned by the playback worker. */
void music_init(void);
void music_update(void);
void music_destroy(void);
int music_idle_fd(void);
bool music_is_ready(void);
const struct music_info *music_get_info(void);
uint8_t *music_get_cover(size_t *size);
void music_strip_extension(char *title);
bool music_list_library(void (*add_song)(void *, const char *), void *data);
bool music_play_uri(const char *uri);
bool music_play_pause(void);
bool music_next(void);
bool music_previous(void);

#endif
