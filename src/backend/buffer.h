#ifndef BUFFER_H
#define BUFFER_H

#include <stddef.h>
#include <stdbool.h>
#include <cairo.h>
#include <wayland-client.h>

struct buffer
{
    struct wl_buffer *wl_buffer;

    void *pixels;
    size_t byte_count;

    cairo_surface_t *image;
    cairo_t *painter;

    int width;
    int height;
    bool busy;
    void (*on_available)(void *data);
    void *data;
};

void buffer_init(struct buffer *buffer, struct wl_shm *shm, int width, int height);
void buffer_update(struct buffer *buffer, struct wl_surface *surface);
void buffer_destroy(struct buffer *buffer);

void buffer_set_listener(struct buffer *buffer, void (*available)(void *), void *data);

#endif
