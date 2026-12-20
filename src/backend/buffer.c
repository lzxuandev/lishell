#include "buffer.h"

#include <sys/mman.h>
#include <unistd.h>

static void on_release(void *data, struct wl_buffer *)
{
    struct buffer *buffer = data;
    buffer->busy = false;
    buffer->on_available(buffer->data);
}

static const struct wl_buffer_listener buffer_listener = {.release = on_release};

void buffer_init(struct buffer *buffer, struct wl_shm *shm, int width, int height)
{
    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, width);
    *buffer = (struct buffer){.width = width, .height = height, .byte_count = (size_t)stride * height};
    int fd = memfd_create("lishell-buffer", MFD_CLOEXEC);
    ftruncate(fd, buffer->byte_count);
    buffer->pixels = mmap(NULL, buffer->byte_count, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, buffer->byte_count);
    close(fd);
    buffer->wl_buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    wl_buffer_add_listener(buffer->wl_buffer, &buffer_listener, buffer);
    buffer->image = cairo_image_surface_create_for_data(buffer->pixels, CAIRO_FORMAT_ARGB32, width, height, stride);
    buffer->painter = cairo_create(buffer->image);
}

void buffer_update(struct buffer *buffer, struct wl_surface *surface)
{
    cairo_surface_flush(buffer->image);
    wl_surface_attach(surface, buffer->wl_buffer, 0, 0);
    buffer->busy = true;
}

void buffer_destroy(struct buffer *buffer)
{
    cairo_destroy(buffer->painter);
    cairo_surface_destroy(buffer->image);
    wl_buffer_destroy(buffer->wl_buffer);
    munmap(buffer->pixels, buffer->byte_count);
    *buffer = (struct buffer){0};
}

void buffer_set_listener(struct buffer *buffer, void (*available)(void *), void *data)
{
    buffer->on_available = available;
    buffer->data = data;
}
