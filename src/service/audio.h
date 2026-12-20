#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>
#include "core/event.h"
#include <stdbool.h>
#include <wayland-util.h>
#include "spa/utils/hook.h"

#define AUDIO_MAX_VOLUME 120
#define AUDIO_MAX_CHANNELS 64
#define AUDIO_SPECTRUM_BANDS 5

typedef void (*audio_callback)(void *data, bool initial);

struct audio_node
{
    struct wl_list link;
    uint32_t id;
    uint32_t version;
    uint64_t serial;
    uint32_t device_id;
    char name[];
};

struct audio
{
    struct pw_main_loop *main_loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_registry *registry;
    struct pw_metadata *metadata;
    struct pw_node *node;
    struct pw_device *device;

    struct spa_hook registry_listener;
    struct spa_hook metadata_listener;
    struct spa_hook node_listener;
    struct spa_hook device_listener;

    struct wl_list nodes;
    uint32_t metadata_id;
    uint32_t node_id;
    uint64_t node_serial;
    uint32_t node_device_id, device_id;
    int32_t profile_device;
    int32_t route_index;
    char default_sink[512];

    struct event *event;
    struct event_subscriber subscriber;
    bool ready;
    bool muted;
    int volume;
    float channels[AUDIO_MAX_CHANNELS];
    uint32_t channel_count;

    audio_callback callback;
    void *data;
};

void audio_init(struct event *event, audio_callback callback, void *data);
void audio_update(void);
void audio_destroy(void);

bool audio_is_ready(void);

int audio_get_volume(void);
bool audio_get_muted(void);

void audio_set_volume(int volume);
void audio_set_muted(bool muted);
void audio_toggle_mute(void);

void audio_spectrum_set_enabled(bool enabled);
void audio_spectrum_read(float levels[AUDIO_SPECTRUM_BANDS]);

#endif
