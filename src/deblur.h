#ifndef DEBLUR_H
#define DEBLUR_H

typedef enum {
    ALGORITHM_WIENER = 0,
    ALGORITHM_RICHARDSON_LUCY,
    ALGORITHM_TV_RICHARDSON_LUCY,
    ALGORITHM_UNSHARP,
    ALGORITHM_COUNT
} Algorithm;

const char *algorithm_name(Algorithm algorithm);
unsigned char *deblur_region(const unsigned char *pixels, int width, int height,
                             Algorithm algorithm, double sigma);

#endif
