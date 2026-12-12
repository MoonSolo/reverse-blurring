#ifndef IMAGE_H
#define IMAGE_H

typedef struct {
    int width;
    int height;
    unsigned char *pixels;
    double *luma;
} Image;

Image *image_load(const char *path);
int image_save(const Image *image, const char *path);
void image_free(Image *image);
void image_refresh_luma(Image *image);

#endif
