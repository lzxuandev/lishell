#ifndef CORE_IMAGE_H
#define CORE_IMAGE_H

#include <cairo.h>
#include <stddef.h>
#include <stdint.h>

cairo_surface_t *image_load_file(const char *path, int pixels);
cairo_surface_t *image_load(const uint8_t *data, size_t size);

#endif
