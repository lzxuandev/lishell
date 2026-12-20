#include "image.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <math.h>

#define IMAGE_MAX_SIZE 256

/* Decoder */

static void on_size_prepared(GdkPixbufLoader *loader, int width, int height, gpointer data)
{
    int max_size = GPOINTER_TO_INT(data);
    if (max_size <= 0) max_size = IMAGE_MAX_SIZE;

    if (width <= 0 || height <= 0 || (width <= max_size && height <= max_size)) return;

    double scale = (double)max_size / fmax(width, height);
    gdk_pixbuf_loader_set_size(loader, (int)fmax(1, round(width * scale)), (int)fmax(1, round(height * scale)));
}

static cairo_surface_t *image_convert(GdkPixbuf *pixbuf)
{
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    int channels = gdk_pixbuf_get_n_channels(pixbuf);
    int stride = gdk_pixbuf_get_rowstride(pixbuf);
    const uint8_t *pixels = gdk_pixbuf_read_pixels(pixbuf);

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }

    cairo_surface_flush(surface);
    uint8_t *data = cairo_image_surface_get_data(surface);
    int dest_stride = cairo_image_surface_get_stride(surface);

    /* Cairo uses native-endian ARGB with premultiplied color channels. */
    for (int y = 0; y < height; y++) {
        const uint8_t *src = pixels + y * stride;
        uint32_t *dst = (uint32_t *)(data + y * dest_stride);

        for (int x = 0; x < width; x++, src += channels) {
            uint32_t a = channels == 4 ? src[3] : 255;
            uint32_t r = (src[0] * a + 127) / 255;
            uint32_t g = (src[1] * a + 127) / 255;
            uint32_t b = (src[2] * a + 127) / 255;
            dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }

    cairo_surface_mark_dirty(surface);
    return surface;
}

cairo_surface_t *image_load_file(const char *path, int pixels)
{
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(path, pixels, pixels, TRUE, NULL);
    if (!pixbuf) return NULL;
    cairo_surface_t *image = image_convert(pixbuf);
    g_object_unref(pixbuf);
    return image;
}

static cairo_surface_t *image_load_data(const uint8_t *data, size_t size, int max_size)
{
    if (!data || !size) return NULL;

    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(on_size_prepared), GINT_TO_POINTER(max_size));

    gboolean written = gdk_pixbuf_loader_write(loader, data, size, NULL);
    gboolean closed = gdk_pixbuf_loader_close(loader, NULL);
    cairo_surface_t *surface = NULL;
    if (written && closed) {
        GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
        if (pixbuf) surface = image_convert(pixbuf);
    }

    g_object_unref(loader);
    return surface;
}

cairo_surface_t *image_load(const uint8_t *data, size_t size)
{
    return image_load_data(data, size, IMAGE_MAX_SIZE);
}
