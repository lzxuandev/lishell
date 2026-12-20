#include "audio.h"

#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/props.h>
#include <spa/param/route.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#include <spa/pod/parser.h>
#include <spa/utils/json.h>
#include <spa/utils/string.h>

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <sys/epoll.h>
#include <stdlib.h>
#include <string.h>

static struct audio audio;

/* Default sink monitor. Without RT_PROCESS, capture and reads share the event loop. */

enum { spectrum_rate = 48000, spectrum_size = 2048 };

static struct
{
    struct pw_stream *stream;
    struct spa_hook listener;
    bool enabled;
    bool fresh;
    unsigned next;
    unsigned count;
    float samples[spectrum_size];
    float window[spectrum_size];
} spectrum;

static void on_spectrum_process(void *data)
{
    struct pw_stream *stream = data;
    struct pw_buffer *buffer;
    while ((buffer = pw_stream_dequeue_buffer(stream))) {
        if (buffer->buffer->n_datas) {
            const struct spa_data *plane = &buffer->buffer->datas[0];
            const struct spa_chunk *chunk = plane->chunk;
            if (plane->data && plane->maxsize && chunk && !(chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) {
                uint32_t offset = chunk->offset % plane->maxsize;
                uint32_t size = SPA_MIN(chunk->size, plane->maxsize - offset);
                const uint8_t *samples = (const uint8_t *)plane->data + offset;
                for (uint32_t i = 0; i + sizeof(float) <= size; i += sizeof(float)) {
                    float sample = 0;
                    if (!(chunk->flags & SPA_CHUNK_FLAG_EMPTY)) memcpy(&sample, samples + i, sizeof(sample));
                    spectrum.samples[spectrum.next] = isfinite(sample) ? sample : 0;
                    spectrum.next = (spectrum.next + 1) % spectrum_size;
                    if (spectrum.count < spectrum_size) spectrum.count++;
                    spectrum.fresh = true;
                }
            }
        }
        pw_stream_queue_buffer(stream, buffer);
    }
}

static const struct pw_stream_events spectrum_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .process = on_spectrum_process,
};

static void spectrum_disconnect(void)
{
    if (spectrum.stream) {
        spa_hook_remove(&spectrum.listener);
        pw_stream_destroy(spectrum.stream);
        spectrum.stream = NULL;
    }
    spectrum.fresh = false;
    spectrum.next = spectrum.count = 0;
}

static void spectrum_connect(void)
{
    if (!spectrum.enabled || spectrum.stream || !audio.core || !audio.node_serial) return;

    struct pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture",
                                                    PW_KEY_MEDIA_ROLE, "Music", PW_KEY_STREAM_CAPTURE_SINK, "true",
                                                    "node.dont-fallback", "true", "node.dont-move", "true", NULL);
    if (!props) return;
    if (pw_properties_setf(props, PW_KEY_TARGET_OBJECT, "%" PRIu64, audio.node_serial) < 0) {
        pw_properties_free(props);
        return;
    }
    spectrum.stream = pw_stream_new(audio.core, "Lishell spectrum", props);
    if (!spectrum.stream) return;

    pw_stream_add_listener(spectrum.stream, &spectrum.listener, &spectrum_events, spectrum.stream);

    uint8_t buffer[256];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    struct spa_audio_info_raw format = {
        .format = SPA_AUDIO_FORMAT_F32,
        .rate = spectrum_rate,
        .channels = 1,
        .position = {SPA_AUDIO_CHANNEL_MONO},
    };
    const struct spa_pod *param = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format);
    if (!param || pw_stream_connect(spectrum.stream, PW_DIRECTION_INPUT, PW_ID_ANY,
                                   PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, &param, 1) < 0)
        spectrum_disconnect();
}

void audio_spectrum_set_enabled(bool enabled)
{
    spectrum.enabled = enabled;
    if (enabled) {
        for (unsigned i = 0; i < spectrum_size; i++) {
            spectrum.window[i] = 0.5f - 0.5f * cosf(2 * M_PI * i / spectrum_size);
        }
        spectrum_connect();
    } else {
        spectrum_disconnect();
    }
}

void audio_spectrum_read(float levels[AUDIO_SPECTRUM_BANDS])
{
    memset(levels, 0, AUDIO_SPECTRUM_BANDS * sizeof(*levels));
    if (!spectrum.fresh || spectrum.count < spectrum_size) return;
    spectrum.fresh = false;

    /* Window the latest samples and reorder them for an in-place radix-2 FFT. */
    float real[spectrum_size], imag[spectrum_size] = {0};
    for (unsigned i = 0, j = 0; i < spectrum_size; i++) {
        real[j] = spectrum.samples[(spectrum.next + i) % spectrum_size] * spectrum.window[i];
        for (unsigned bit = spectrum_size / 2; bit; bit >>= 1) {
            j ^= bit;
            if (j & bit) break;
        }
    }
    for (unsigned len = 2; len <= spectrum_size; len *= 2) {
        float cos_step = cosf(2 * M_PI / len), sin_step = -sinf(2 * M_PI / len);
        for (unsigned start = 0; start < spectrum_size; start += len) {
            float wr = 1, wi = 0;
            for (unsigned i = start; i < start + len / 2; i++) {
                unsigned j = i + len / 2;
                float r = wr * real[j] - wi * imag[j], im = wr * imag[j] + wi * real[j];
                real[j] = real[i] - r;
                imag[j] = imag[i] - im;
                real[i] += r;
                imag[i] += im;
                float next_wr = wr * cos_step - wi * sin_step;
                wi = wr * sin_step + wi * cos_step;
                wr = next_wr;
            }
        }
    }

    static const unsigned edges[AUDIO_SPECTRUM_BANDS + 1] = {45, 180, 600, 2000, 6000, 16000};
    for (unsigned band = 0; band < AUDIO_SPECTRUM_BANDS; band++) {
        float peak = 0;
        for (unsigned i = 1; i < spectrum_size / 2; i++) {
            unsigned hz = i * spectrum_rate / spectrum_size;
            if (hz < edges[band]) continue;
            if (hz >= edges[band + 1]) break;
            peak = fmaxf(peak, real[i] * real[i] + imag[i] * imag[i]);
        }
        /* Normalize for the Hann window, then map -60 to 0 dBFS to bar height. */
        float power = peak * (16.0f / (spectrum_size * spectrum_size));
        if (power > 1e-6f) levels[band] = fminf(1, 1 + log10f(power) / 6);
    }
}

/* Volume */

static int volume_to_percent(float volume)
{
    if (!isfinite(volume) || volume <= 0.0f) return 0;

    return (int)lround(fmin(cbrt(volume) * 100.0, INT_MAX));
}

static float percent_to_volume(int percent)
{
    double value = percent > 0 ? percent / 100.0 : 0.0;
    return (float)(value * value * value);
}

static float max_channel_volume(void)
{
    float maximum = 0.0f;

    for (uint32_t i = 0; i < audio.channel_count; i++) {
        if (audio.channels[i] > maximum) maximum = audio.channels[i];
    }

    return maximum;
}

/* Node */

static void on_node_param(void *data, int seq, uint32_t id, uint32_t index, uint32_t next, const struct spa_pod *param)
{
    (void)data;
    (void)seq;
    (void)index;
    (void)next;

    if (id != SPA_PARAM_Props || !param) return;

    bool muted = audio.muted;
    float volume = -1.0f;
    const struct spa_pod *channels = NULL;

    int result = spa_pod_parse_object(param, SPA_TYPE_OBJECT_Props, NULL, SPA_PROP_mute, SPA_POD_OPT_Bool(&muted),
                                      SPA_PROP_volume, SPA_POD_OPT_Float(&volume), SPA_PROP_channelVolumes,
                                      SPA_POD_OPT_Pod(&channels));

    if (result < 0) return;

    if (channels) {
        audio.channel_count = spa_pod_copy_array(channels, SPA_TYPE_Float, audio.channels, AUDIO_MAX_CHANNELS);
        if (audio.channel_count > 0) volume = max_channel_volume();
    }

    /* Initial values populate the pill without raising a change notification. */
    bool was_ready = audio.ready;
    int percent = audio.volume;

    if (isfinite(volume) && volume >= 0.0f) {
        percent = volume_to_percent(volume);
        audio.ready = true;
    }

    bool changed = audio.volume != percent || audio.muted != muted;
    audio.volume = percent;
    audio.muted = muted;

    if (audio.ready && (!was_ready || changed)) audio.callback(audio.data, !was_ready);
}

static void on_route_param(void *, int, uint32_t id, uint32_t, uint32_t, const struct spa_pod *param)
{
    if (id != SPA_PARAM_Route || !param) return;

    int32_t index, device;
    if (spa_pod_parse_object(param, SPA_TYPE_OBJECT_ParamRoute, NULL, SPA_PARAM_ROUTE_index, SPA_POD_Int(&index),
                             SPA_PARAM_ROUTE_device, SPA_POD_Int(&device)) >= 0 && device == audio.profile_device)
        audio.route_index = index;
}

static const struct pw_device_events device_events = {
    .version = PW_VERSION_DEVICE_EVENTS,
    .param = on_route_param,
};

static void unbind_device(void)
{
    if (audio.device) {
        spa_hook_remove(&audio.device_listener);
        pw_proxy_destroy((struct pw_proxy *)audio.device);
        audio.device = NULL;
    }
    audio.device_id = SPA_ID_INVALID;
    audio.route_index = -1;
}

static void on_node_info(void *, const struct pw_node_info *info)
{
    if (!(info->change_mask & PW_NODE_CHANGE_MASK_PROPS) || !info->props) return;

    uint32_t device_id = audio.node_device_id;
    int32_t profile_device = -1;
    spa_atou32(spa_dict_lookup(info->props, PW_KEY_DEVICE_ID), &device_id, 10);
    spa_atoi32(spa_dict_lookup(info->props, "card.profile.device"), &profile_device, 10);
    if (audio.device && audio.device_id == device_id && audio.profile_device == profile_device) return;

    unbind_device();
    if (device_id == SPA_ID_INVALID || profile_device < 0) return;
    audio.device = pw_registry_bind(audio.registry, device_id, PW_TYPE_INTERFACE_Device, PW_VERSION_DEVICE, 0);
    if (!audio.device) return;

    audio.device_id = device_id;
    audio.profile_device = profile_device;
    pw_device_add_listener(audio.device, &audio.device_listener, &device_events, NULL);
    uint32_t params[] = {SPA_PARAM_Route};
    if (pw_device_subscribe_params(audio.device, params, 1) < 0) unbind_device();
}

static const struct pw_node_events node_events = {
    .version = PW_VERSION_NODE_EVENTS,
    .info = on_node_info,
    .param = on_node_param,
};

static void unbind_node(void)
{
    spectrum_disconnect();
    unbind_device();
    if (audio.node) {
        spa_hook_remove(&audio.node_listener);
        pw_proxy_destroy((struct pw_proxy *)audio.node);
        audio.node = NULL;
    }

    audio.node_id = SPA_ID_INVALID;
    audio.node_serial = 0;
    audio.channel_count = 0;
    audio.volume = 0;
    audio.muted = false;
    audio.ready = false;
}

static void select_default_sink(void)
{
    struct audio_node *node;
    struct audio_node *selected = NULL;

    wl_list_for_each (node, &audio.nodes, link) {
        if (strcmp(node->name, audio.default_sink) == 0) {
            selected = node;
            break;
        }
    }

    if (selected && audio.node_id == selected->id) return;

    unbind_node();

    if (!selected) return;

    audio.node = pw_registry_bind(audio.registry, selected->id, PW_TYPE_INTERFACE_Node, selected->version, 0);
    if (!audio.node) return;

    audio.node_id = selected->id;
    audio.node_serial = selected->serial;
    audio.node_device_id = selected->device_id;
    pw_node_add_listener(audio.node, &audio.node_listener, &node_events, NULL);

    uint32_t params[] = {SPA_PARAM_Props};
    if (pw_node_subscribe_params(audio.node, params, 1) < 0) {
        unbind_node();
        return;
    }
    spectrum_connect();
}

/* Metadata */

static int on_metadata_property(void *data, uint32_t subject, const char *key, const char *type, const char *value)
{
    (void)data;
    (void)type;

    if (subject != PW_ID_CORE || (key && strcmp(key, "default.audio.sink") != 0)) return 0;

    if (!key || !value ||
        spa_json_str_object_find(value, strlen(value), "name", audio.default_sink, sizeof(audio.default_sink)) < 0)
        audio.default_sink[0] = '\0';

    select_default_sink();
    return 0;
}

static const struct pw_metadata_events metadata_events = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = on_metadata_property,
};

static void unbind_metadata(void)
{
    if (audio.metadata) {
        spa_hook_remove(&audio.metadata_listener);
        pw_proxy_destroy((struct pw_proxy *)audio.metadata);
        audio.metadata = NULL;
    }

    audio.metadata_id = SPA_ID_INVALID;
    audio.default_sink[0] = '\0';
}

/* Registry */

static void on_global(void *data, uint32_t id, uint32_t permissions, const char *type, uint32_t version,
                      const struct spa_dict *props)
{
    (void)data;
    (void)permissions;

    if (!props) return;

    if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
        const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
        if (audio.metadata || !name || strcmp(name, "default") != 0) return;

        version = SPA_MIN(version, (uint32_t)PW_VERSION_METADATA);
        audio.metadata = pw_registry_bind(audio.registry, id, type, version, 0);
        if (!audio.metadata) return;

        audio.metadata_id = id;
        pw_metadata_add_listener(audio.metadata, &audio.metadata_listener, &metadata_events, NULL);
        return;
    }

    if (strcmp(type, PW_TYPE_INTERFACE_Node) != 0) return;

    const char *media_class = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    if (!media_class || strcmp(media_class, "Audio/Sink") != 0 || !name || !*name) return;

    struct audio_node *node = malloc(sizeof(*node) + strlen(name) + 1);
    node->id = id;
    node->version = SPA_MIN(version, (uint32_t)PW_VERSION_NODE);
    node->serial = 0;
    spa_atou64(spa_dict_lookup(props, PW_KEY_OBJECT_SERIAL), &node->serial, 10);
    node->device_id = SPA_ID_INVALID;
    spa_atou32(spa_dict_lookup(props, PW_KEY_DEVICE_ID), &node->device_id, 10);
    strcpy(node->name, name);
    wl_list_insert(audio.nodes.prev, &node->link);

    select_default_sink();
}

static void on_global_remove(void *data, uint32_t id)
{
    (void)data;

    if (audio.metadata && id == audio.metadata_id) {
        unbind_metadata();
        unbind_node();
        return;
    }

    if (audio.device && audio.device_id == id) unbind_device();

    struct audio_node *node;
    wl_list_for_each (node, &audio.nodes, link) {
        if (node->id != id) continue;

        wl_list_remove(&node->link);
        free(node);
        select_default_sink();
        return;
    }
}

static const struct pw_registry_events registry_events = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = on_global,
    .global_remove = on_global_remove,
};

/* Event Loop */

static void on_audio_event(uint32_t, void *)
{
    audio_update();
}

/* Public API */

void audio_init(struct event *event, audio_callback callback, void *data)
{
    audio.callback = callback;
    audio.data = data;

    audio.node_id = SPA_ID_INVALID;
    audio.metadata_id = SPA_ID_INVALID;
    wl_list_init(&audio.nodes);

    pw_init(NULL, NULL);
    audio.main_loop = pw_main_loop_new(NULL);

    struct pw_loop *loop = pw_main_loop_get_loop(audio.main_loop);
    pw_loop_enter(loop);

    audio.context = pw_context_new(loop, NULL, 0);
    audio.core = pw_context_connect(audio.context, NULL, 0);
    if (!audio.core) return;
    audio.registry = pw_core_get_registry(audio.core, PW_VERSION_REGISTRY, 0);
    pw_registry_add_listener(audio.registry, &audio.registry_listener, &registry_events, NULL);
    audio.subscriber.fd = pw_loop_get_fd(loop);
    audio.subscriber.callback = on_audio_event;
    audio.event = event;
    event_add(event, &audio.subscriber, EPOLLIN);
}

void audio_update(void)
{
    struct pw_loop *loop = pw_main_loop_get_loop(audio.main_loop);
    pw_loop_iterate(loop, 0);
}

void audio_destroy(void)
{
    spectrum.enabled = false;
    if (audio.event) event_remove(audio.event, &audio.subscriber);

    unbind_node();
    unbind_metadata();

    if (audio.registry) {
        spa_hook_remove(&audio.registry_listener);
        pw_proxy_destroy((struct pw_proxy *)audio.registry);
    }

    struct audio_node *node, *next;
    wl_list_for_each_safe (node, next, &audio.nodes, link) {
        wl_list_remove(&node->link);
        free(node);
    }

    if (audio.core) pw_core_disconnect(audio.core);
    if (audio.context) pw_context_destroy(audio.context);
    if (audio.main_loop) {
        pw_loop_leave(pw_main_loop_get_loop(audio.main_loop));
        pw_main_loop_destroy(audio.main_loop);
    }

    pw_deinit();
    audio = (struct audio){0};
}

bool audio_is_ready(void)
{
    return audio.ready;
}

int audio_get_volume(void)
{
    return audio.volume;
}

bool audio_get_muted(void)
{
    return audio.muted;
}

static void set_sink_props(const struct spa_pod *props)
{
    if (!props) return;
    if (audio.device && audio.route_index >= 0) {
        // WirePlumber's mixer reads the device route, not the sink node's local override.
        uint8_t buffer[2048];
        struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
        struct spa_pod *route = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamRoute, SPA_PARAM_Route,
                                                          SPA_PARAM_ROUTE_index, SPA_POD_Int(audio.route_index),
                                                          SPA_PARAM_ROUTE_device, SPA_POD_Int(audio.profile_device),
                                                          SPA_PARAM_ROUTE_props, SPA_POD_Pod(props),
                                                          SPA_PARAM_ROUTE_save, SPA_POD_Bool(true));
        if (route) pw_device_set_param(audio.device, SPA_PARAM_Route, 0, route);
    } else {
        pw_node_set_param(audio.node, SPA_PARAM_Props, 0, props);
    }
}

void audio_set_volume(int volume)
{
    if (!audio.node || !audio.ready) return;

    float target = percent_to_volume(volume);
    uint8_t buffer[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    struct spa_pod *param;

    if (audio.channel_count > 0) {
        float channels[AUDIO_MAX_CHANNELS];
        float maximum = max_channel_volume();

        /* Scale all channels together to preserve the current balance. */
        for (uint32_t i = 0; i < audio.channel_count; i++)
            channels[i] = maximum > 0 ? audio.channels[i] / maximum * target : target;

        param = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props, SPA_PROP_channelVolumes,
                                           SPA_POD_Array(sizeof(float), SPA_TYPE_Float, audio.channel_count, channels));
    } else {
        param = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props, SPA_PROP_volume,
                                           SPA_POD_Float(target));
    }

    set_sink_props(param);
}

void audio_set_muted(bool muted)
{
    if (!audio.node || !audio.ready) return;

    uint8_t buffer[256];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    struct spa_pod *param = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props, SPA_PROP_mute,
                                                       SPA_POD_Bool(muted));

    set_sink_props(param);
}

void audio_toggle_mute(void)
{
    audio_set_muted(!audio.muted);
}
