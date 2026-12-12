#ifndef DEBLUR_H
#define DEBLUR_H

typedef enum {
    ALGORITHM_WIENER = 0,
    ALGORITHM_RICHARDSON_LUCY,
    ALGORITHM_TV_RICHARDSON_LUCY,
    ALGORITHM_UNSHARP,
    ALGORITHM_MOTION,
    ALGORITHM_COUNT
} Algorithm;

typedef struct {
    double sigma;
    int iterations;
    double noise;
    double cutoff;
    double tv_weight;
    double amount;
    double angle;
    double length;
} DeblurParams;

typedef struct {
    double angle;
    double length;
} MotionReport;

const char *algorithm_name(Algorithm algorithm);
void deblur_default_params(Algorithm algorithm, DeblurParams *params);
unsigned char *deblur_region(const unsigned char *pixels, int width, int height,
                             Algorithm algorithm, const DeblurParams *params,
                             MotionReport *report);

#endif
