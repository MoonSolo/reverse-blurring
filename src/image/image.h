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
unsigned char *image_extract_region(const unsigned char *pixels, int width,
                                    int x, int y, int region_width, int region_height);
void image_paste_region(unsigned char *pixels, int width,
                        int x, int y, int region_width, int region_height,
                        const unsigned char *region);
void image_free(Image *image);
void image_refresh_luma(Image *image);

#endif
