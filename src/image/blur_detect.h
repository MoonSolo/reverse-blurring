#ifndef BLUR_DETECT_H
#define BLUR_DETECT_H

#include "image/image.h"

typedef struct {
    int x;
    int y;
    int width;
    int height;
    double sigma;
} BlurZone;

typedef struct {
    BlurZone *items;
    int count;
} ZoneList;

typedef struct {
    int enabled;
    int x;
    int y;
    int width;
    int height;
} ZoneSelection;

ZoneList detect_blur_zones(const Image *image, ZoneSelection selection);
void zone_list_clear(ZoneList *list);

#endif
