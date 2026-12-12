#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdlib.h>
#include <string.h>

#include "image/image.h"

static void update_luma(Image *image)
{
    size_t count = (size_t)image->width * (size_t)image->height;
    for (size_t index = 0; index < count; index++) {
        const unsigned char *pixel = image->pixels + index * 3;
        image->luma[index] = (0.299 * pixel[0] + 0.587 * pixel[1] + 0.114 * pixel[2]) / 255.0;
    }
}

Image *image_load(const char *path)
{
    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(path, &error);
    if (!pixbuf) {
        g_printerr("Cannot open image '%s': %s\n", path, error->message);
        g_clear_error(&error);
        return NULL;
    }

    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    int channels = gdk_pixbuf_get_n_channels(pixbuf);
    int stride = gdk_pixbuf_get_rowstride(pixbuf);
    guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);

    Image *image = g_new0(Image, 1);
    image->width = width;
    image->height = height;
    image->pixels = malloc((size_t)width * (size_t)height * 3);
    image->luma = malloc(sizeof(double) * (size_t)width * (size_t)height);
    if (!image->pixels || !image->luma) {
        image_free(image);
        g_object_unref(pixbuf);
        return NULL;
    }

    for (int row = 0; row < height; row++) {
        const guchar *source = pixels + (size_t)row * (size_t)stride;
        unsigned char *target = image->pixels + (size_t)row * (size_t)width * 3;
        for (int column = 0; column < width; column++) {
            const guchar *pixel = source + (size_t)column * (size_t)channels;
            target[column * 3] = pixel[0];
            target[column * 3 + 1] = pixel[1];
            target[column * 3 + 2] = pixel[2];
        }
    }

    g_object_unref(pixbuf);
    update_luma(image);
    return image;
}

unsigned char *image_extract_region(const unsigned char *pixels, int width,
                                    int x, int y, int region_width, int region_height)
{
    unsigned char *region = malloc((size_t)region_width * (size_t)region_height * 3);
    if (!region)
        return NULL;
    for (int row = 0; row < region_height; row++)
        memcpy(region + (size_t)row * (size_t)region_width * 3,
               pixels + ((size_t)(y + row) * (size_t)width + (size_t)x) * 3,
               (size_t)region_width * 3);
    return region;
}

void image_paste_region(unsigned char *pixels, int width,
                        int x, int y, int region_width, int region_height,
                        const unsigned char *region)
{
    for (int row = 0; row < region_height; row++)
        memcpy(pixels + ((size_t)(y + row) * (size_t)width + (size_t)x) * 3,
               region + (size_t)row * (size_t)region_width * 3,
               (size_t)region_width * 3);
}

int image_save(const Image *image, const char *path)
{
    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_data(
        image->pixels,
        GDK_COLORSPACE_RGB,
        FALSE,
        8,
        image->width,
        image->height,
        image->width * 3,
        NULL,
        NULL);
    if (!pixbuf)
        return 1;

    int status = 0;
    if (!gdk_pixbuf_save(pixbuf, path, "png", &error, NULL)) {
        g_printerr("Cannot save image '%s': %s\n", path, error->message);
        g_clear_error(&error);
        status = 1;
    }
    g_object_unref(pixbuf);
    return status;
}

void image_refresh_luma(Image *image)
{
    if (image && image->pixels && image->luma)
        update_luma(image);
}

void image_free(Image *image)
{
    if (!image)
        return;
    free(image->pixels);
    free(image->luma);
    g_free(image);
}
