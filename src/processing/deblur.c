#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "processing/deblur.h"
#include "processing/fft.h"

#define KERNEL_SIZE 64
#define BLOCK_SIZE 512
#define DEFAULT_SIGMA 0.0
#define DEFAULT_ITERATIONS 25
#define DEFAULT_NOISE 0.03
#define DEFAULT_CUTOFF 0.22
#define DEFAULT_TV_WEIGHT 0.02
#define DEFAULT_AMOUNT 1.5
#define DEFAULT_ANGLE -1.0
#define DEFAULT_LENGTH 0.0
#define WORK_BUDGET 3000000.0
#define PI 3.14159265358979323846

static const char *ALGORITHM_NAMES[ALGORITHM_COUNT] = {
    "Wiener (spectral)",
    "Richardson-Lucy",
    "TV regularised RL",
    "Unsharp mask",
    "Motion (directional)",
};

const char *algorithm_name(Algorithm algorithm)
{
    if (algorithm < 0 || algorithm >= ALGORITHM_COUNT)
        return "";
    return ALGORITHM_NAMES[algorithm];
}

void deblur_default_params(Algorithm algorithm, DeblurParams *params)
{
    (void)algorithm;
    if (!params)
        return;
    params->sigma = DEFAULT_SIGMA;
    params->iterations = DEFAULT_ITERATIONS;
    params->noise = DEFAULT_NOISE;
    params->cutoff = DEFAULT_CUTOFF;
    params->tv_weight = DEFAULT_TV_WEIGHT;
    params->amount = DEFAULT_AMOUNT;
    params->angle = DEFAULT_ANGLE;
    params->length = DEFAULT_LENGTH;
}

static void gaussian_kernel(double sigma, double *kernel, int *radius)
{
    int size = (int)ceil(3.0 * sigma);
    if (size < 1)
        size = 1;
    if (size > KERNEL_SIZE / 2)
        size = KERNEL_SIZE / 2;
    double total = 0.0;
    for (int index = -size; index <= size; index++) {
        double value = exp(-(double)(index * index) / (2.0 * sigma * sigma));
        kernel[index + size] = value;
        total += value;
    }
    for (int index = 0; index <= 2 * size; index++)
        kernel[index] /= total;
    *radius = size;
}

static double clamp01(double value)
{
    if (value < 0.0)
        return 0.0;
    if (value > 1.0)
        return 1.0;
    return value;
}

static int inspect_clamp(int value, int limit)
{
    if (value < 0)
        return 0;
    if (value >= limit)
        return limit - 1;
    return value;
}

static void blur_separable(const double *source, double *target, int width, int height, double sigma)
{
    double kernel[KERNEL_SIZE];
    int radius = 0;
    gaussian_kernel(sigma, kernel, &radius);
    double *temporary = malloc(sizeof(double) * (size_t)width * (size_t)height);
    if (!temporary)
        return;

    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            double total = 0.0;
            for (int offset = -radius; offset <= radius; offset++)
                total += kernel[offset + radius] *
                         source[(size_t)row * (size_t)width + (size_t)inspect_clamp(column + offset, width)];
            temporary[(size_t)row * (size_t)width + (size_t)column] = total;
        }
    }

    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            double total = 0.0;
            for (int offset = -radius; offset <= radius; offset++)
                total += kernel[offset + radius] *
                         temporary[(size_t)inspect_clamp(row + offset, height) * (size_t)width + (size_t)column];
            target[(size_t)row * (size_t)width + (size_t)column] = total;
        }
    }

    free(temporary);
}

static int next_power_of_two(int value)
{
    int result = 1;
    while (result < value)
        result <<= 1;
    return result;
}

static void spectral_restore(const double *source, double *target, int width, int height,
                             const double *psf, int radius, double noise, double cutoff)
{
    int psf_width = 2 * radius + 1;

    int transform_width = next_power_of_two(width);
    int transform_height = next_power_of_two(height);
    int minimum = 2 * radius + 1;
    if (transform_width < minimum)
        transform_width = next_power_of_two(minimum);
    if (transform_height < minimum)
        transform_height = next_power_of_two(minimum);

    size_t total = (size_t)transform_width * (size_t)transform_height;
    double *real = calloc(total, sizeof(double));
    double *imag = calloc(total, sizeof(double));
    double *psf_real = calloc(total, sizeof(double));
    double *psf_imag = calloc(total, sizeof(double));
    if (!real || !imag || !psf_real || !psf_imag) {
        free(real);
        free(imag);
        free(psf_real);
        free(psf_imag);
        return;
    }

    for (int offset_y = -radius; offset_y <= radius; offset_y++) {
        int row = ((offset_y % transform_height) + transform_height) % transform_height;
        for (int offset_x = -radius; offset_x <= radius; offset_x++) {
            int column = ((offset_x % transform_width) + transform_width) % transform_width;
            psf_real[(size_t)row * (size_t)transform_width + (size_t)column] =
                psf[(size_t)(offset_y + radius) * (size_t)psf_width + (size_t)(offset_x + radius)];
        }
    }
    fft_2d(psf_real, psf_imag, transform_width, transform_height, 0);

    for (int row = 0; row < height; row++)
        memcpy(real + (size_t)row * (size_t)transform_width,
               source + (size_t)row * (size_t)width,
               sizeof(double) * (size_t)width);
    fft_2d(real, imag, transform_width, transform_height, 0);

    for (int row = 0; row < transform_height; row++) {
        double frequency_y = row <= transform_height / 2
                                 ? (double)row / (double)transform_height
                                 : -(double)(transform_height - row) / (double)transform_height;
        for (int column = 0; column < transform_width; column++) {
            size_t index = (size_t)row * (size_t)transform_width + (size_t)column;
            double frequency_x = column <= transform_width / 2
                                     ? (double)column / (double)transform_width
                                     : -(double)(transform_width - column) / (double)transform_width;
            double magnitude = psf_real[index] * psf_real[index] + psf_imag[index] * psf_imag[index];
            double weight_real = psf_real[index] / (magnitude + noise);
            double weight_imag = -psf_imag[index] / (magnitude + noise);
            double frequency = hypot(frequency_x, frequency_y) / cutoff;
            double taper = exp(-frequency * frequency * frequency * frequency);
            weight_real *= taper;
            weight_imag *= taper;
            double value_real = real[index] * weight_real - imag[index] * weight_imag;
            double value_imag = real[index] * weight_imag + imag[index] * weight_real;
            real[index] = value_real;
            imag[index] = value_imag;
        }
    }

    fft_2d(real, imag, transform_width, transform_height, 1);

    for (int row = 0; row < height; row++)
        memcpy(target + (size_t)row * (size_t)width,
               real + (size_t)row * (size_t)transform_width,
               sizeof(double) * (size_t)width);

    free(real);
    free(imag);
    free(psf_real);
    free(psf_imag);
}

static void wiener(const double *source, double *target, int width, int height, double sigma,
                   double noise, double cutoff)
{
    double kernel[KERNEL_SIZE];
    int radius = 0;
    gaussian_kernel(sigma, kernel, &radius);
    if (radius < 1)
        radius = 1;
    int size = 2 * radius + 1;
    double *psf = malloc(sizeof(double) * (size_t)size * (size_t)size);
    if (!psf)
        return;
    for (int row = 0; row < size; row++)
        for (int column = 0; column < size; column++)
            psf[(size_t)row * (size_t)size + (size_t)column] = kernel[row] * kernel[column];
    spectral_restore(source, target, width, height, psf, radius, noise, cutoff);
    free(psf);
}

static double estimate_motion_angle(const double *luma, int width, int height)
{
    double sum_x = 0.0;
    double sum_y = 0.0;
    double sum_xy = 0.0;
    if (width < 3 || height < 3)
        return 0.0;
    for (int row = 1; row < height - 1; row++) {
        for (int column = 1; column < width - 1; column++) {
            size_t index = (size_t)row * (size_t)width + (size_t)column;
            double gradient_x = luma[index + 1] - luma[index - 1];
            double gradient_y = luma[index + (size_t)width] - luma[index - (size_t)width];
            sum_x += gradient_x * gradient_x;
            sum_y += gradient_y * gradient_y;
            sum_xy += gradient_x * gradient_y;
        }
    }
    if (sum_x <= 0.0 && sum_y <= 0.0)
        return 0.0;
    double sharpest = 0.5 * atan2(2.0 * sum_xy, sum_x - sum_y);
    double moved = sharpest + PI / 2.0;
    while (moved < 0.0)
        moved += PI;
    while (moved >= PI)
        moved -= PI;
    return moved * 180.0 / PI;
}

static void motion(const double *source, double *target, int width, int height,
                   double length, double angle, double noise, double cutoff)
{
    int radius = (int)ceil(length);
    if (radius < 1)
        radius = 1;
    if (radius > KERNEL_SIZE / 2)
        radius = KERNEL_SIZE / 2;
    int size = 2 * radius + 1;
    double *psf = calloc((size_t)size * (size_t)size, sizeof(double));
    if (!psf)
        return;

    double radians = angle * PI / 180.0;
    double step_x = cos(radians);
    double step_y = sin(radians);
    int steps = (int)round(length);
    if (steps < 1)
        steps = 1;

    double total = 0.0;
    for (int index = 0; index <= steps; index++) {
        double position = (double)index / (double)steps - 0.5;
        int column = (int)lround(position * length * step_x) + radius;
        int row = (int)lround(position * length * step_y) + radius;
        if (column < 0 || row < 0 || column >= size || row >= size)
            continue;
        psf[(size_t)row * (size_t)size + (size_t)column] += 1.0;
        total += 1.0;
    }
    if (total <= 0.0) {
        free(psf);
        return;
    }
    for (size_t index = 0; index < (size_t)size * (size_t)size; index++)
        psf[index] /= total;

    spectral_restore(source, target, width, height, psf, radius, noise, cutoff);
    free(psf);
}

static void tv_flow(const double *source, double *target, int width, int height, double weight)
{
    if (width < 3 || height < 3) {
        memcpy(target, source, sizeof(double) * (size_t)width * (size_t)height);
        return;
    }

    size_t total = (size_t)width * (size_t)height;
    double *unit_x = malloc(sizeof(double) * total);
    double *unit_y = malloc(sizeof(double) * total);
    if (!unit_x || !unit_y) {
        free(unit_x);
        free(unit_y);
        memcpy(target, source, sizeof(double) * total);
        return;
    }

    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            int right = column + 1 < width ? column + 1 : column;
            int bottom = row + 1 < height ? row + 1 : row;
            double gradient_x = source[(size_t)row * (size_t)width + (size_t)right]
                                - source[(size_t)row * (size_t)width + (size_t)column];
            double gradient_y = source[(size_t)bottom * (size_t)width + (size_t)column]
                                - source[(size_t)row * (size_t)width + (size_t)column];
            double magnitude = hypot(gradient_x, gradient_y) + 0.02;
            size_t index = (size_t)row * (size_t)width + (size_t)column;
            unit_x[index] = gradient_x / magnitude;
            unit_y[index] = gradient_y / magnitude;
        }
    }

    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            size_t index = (size_t)row * (size_t)width + (size_t)column;
            double divergence_x = unit_x[index] - (column > 0 ? unit_x[index - 1] : 0.0);
            double divergence_y = unit_y[index] - (row > 0 ? unit_y[index - (size_t)width] : 0.0);
            target[index] = clamp01(source[index] + weight * (divergence_x + divergence_y));
        }
    }

    free(unit_x);
    free(unit_y);
}

static void richardson_lucy(const double *source, double *target, int width, int height,
                            double sigma, int iterations, int regularised, double tv_weight)
{
    size_t total = (size_t)width * (size_t)height;
    double *estimate = malloc(sizeof(double) * total);
    double *blurred = malloc(sizeof(double) * total);
    double *ratio = malloc(sizeof(double) * total);
    double *relaxed = malloc(sizeof(double) * total);
    double *flow = malloc(sizeof(double) * total);
    if (!estimate || !blurred || !ratio || !relaxed || !flow) {
        free(estimate);
        free(blurred);
        free(ratio);
        free(relaxed);
        free(flow);
        return;
    }

    for (size_t index = 0; index < total; index++) {
        double value = source[index];
        estimate[index] = value < 0.02 ? 0.02 : (value > 0.98 ? 0.98 : value);
    }

    for (int iteration = 0; iteration < iterations; iteration++) {
        blur_separable(estimate, blurred, width, height, sigma);
        for (size_t index = 0; index < total; index++) {
            double observed = clamp01(source[index]);
            double smoothed = blurred[index] < 1e-4 ? 1e-4 : blurred[index];
            ratio[index] = observed / smoothed;
        }
        blur_separable(ratio, relaxed, width, height, sigma);
        for (size_t index = 0; index < total; index++)
            estimate[index] = clamp01(estimate[index] * relaxed[index]);

        if (regularised) {
            blur_separable(estimate, relaxed, width, height, 0.7);
            tv_flow(relaxed, flow, width, height, tv_weight);
            for (size_t index = 0; index < total; index++)
                estimate[index] = clamp01(estimate[index] + (flow[index] - relaxed[index]));
        }
    }

    memcpy(target, estimate, sizeof(double) * total);
    free(estimate);
    free(blurred);
    free(ratio);
    free(relaxed);
    free(flow);
}

static void unsharp(const double *source, double *target, int width, int height, double sigma,
                    double amount)
{
    size_t total = (size_t)width * (size_t)height;
    double *softened = malloc(sizeof(double) * total);
    if (!softened)
        return;
    blur_separable(source, softened, width, height, sigma < 1.0 ? 1.0 : sigma);
    for (size_t index = 0; index < total; index++)
        target[index] = clamp01(source[index] + amount * (source[index] - softened[index]));
    free(softened);
}

static int iteration_count(int area, int requested)
{
    int upper = (int)(WORK_BUDGET / (double)(area > 0 ? area : 1));
    if (upper < 6)
        upper = 6;
    if (requested < 6)
        return 6;
    return requested > upper ? upper : requested;
}

static int reflect_index(int value, int limit)
{
    if (limit <= 1)
        return 0;
    while (value < 0 || value >= limit) {
        if (value < 0)
            value = -value;
        if (value >= limit)
            value = 2 * limit - 2 - value;
    }
    return value;
}

static void extract_padded(const double *source, int width, int height,
                           int origin_x, int origin_y, int block_width, int block_height,
                           int padding, double *target)
{
    int padded_width = block_width + 2 * padding;
    for (int row = 0; row < block_height + 2 * padding; row++) {
        int source_row = reflect_index(origin_y + row - padding, height);
        for (int column = 0; column < block_width + 2 * padding; column++) {
            int source_column = reflect_index(origin_x + column - padding, width);
            target[(size_t)row * (size_t)padded_width + (size_t)column] =
                source[(size_t)source_row * (size_t)width + (size_t)source_column];
        }
    }
}

unsigned char *deblur_region(const unsigned char *pixels, int width, int height,
                             Algorithm algorithm, const DeblurParams *params,
                             MotionReport *report)
{
    if (report) {
        report->angle = 0.0;
        report->length = 0.0;
    }
    if (!params)
        return NULL;
    double sigma = params->sigma;
    if (width <= 0 || height <= 0 || sigma <= 0.0)
        return NULL;

    unsigned char *result = malloc((size_t)width * (size_t)height * 3);
    double *luma = malloc(sizeof(double) * (size_t)width * (size_t)height);
    if (!result || !luma) {
        free(result);
        free(luma);
        return NULL;
    }

    size_t total = (size_t)width * (size_t)height;
    for (size_t index = 0; index < total; index++) {
        const unsigned char *pixel = pixels + index * 3;
        luma[index] = (0.299 * pixel[0] + 0.587 * pixel[1] + 0.114 * pixel[2]) / 255.0;
    }

    int padding = (int)ceil(3.0 * sigma);
    if (padding < 4)
        padding = 4;

    double motion_angle = 0.0;
    double motion_length = 0.0;
    if (algorithm == ALGORITHM_MOTION) {
        motion_angle = params->angle >= 0.0 ? params->angle
                                            : estimate_motion_angle(luma, width, height);
        motion_length = params->length > 0.0 ? params->length : 2.0 * sigma * 1.6;
        if (motion_length < 3.0)
            motion_length = 3.0;
        if (motion_length > 63.0)
            motion_length = 63.0;
        int needed = (int)ceil(motion_length);
        if (padding < needed)
            padding = needed;
        if (report) {
            report->angle = motion_angle;
            report->length = motion_length;
        }
    }

    for (int origin_y = 0; origin_y < height; origin_y += BLOCK_SIZE) {
        int block_height = height - origin_y;
        if (block_height > BLOCK_SIZE)
            block_height = BLOCK_SIZE;
        for (int origin_x = 0; origin_x < width; origin_x += BLOCK_SIZE) {
            int block_width = width - origin_x;
            if (block_width > BLOCK_SIZE)
                block_width = BLOCK_SIZE;

            int padded_width = block_width + 2 * padding;
            int padded_height = block_height + 2 * padding;
            size_t padded_total = (size_t)padded_width * (size_t)padded_height;
            double *padded = malloc(sizeof(double) * padded_total);
            double *restored = malloc(sizeof(double) * padded_total);
            if (!padded || !restored) {
                free(padded);
                free(restored);
                continue;
            }

            extract_padded(luma, width, height, origin_x, origin_y, block_width, block_height,
                           padding, padded);
            memcpy(restored, padded, sizeof(double) * padded_total);

            int iterations = iteration_count(padded_width * padded_height, params->iterations);
            switch (algorithm) {
            case ALGORITHM_WIENER:
                wiener(padded, restored, padded_width, padded_height, sigma,
                       params->noise, params->cutoff);
                break;
            case ALGORITHM_RICHARDSON_LUCY:
                richardson_lucy(padded, restored, padded_width, padded_height, sigma,
                                iterations, 0, params->tv_weight);
                break;
            case ALGORITHM_TV_RICHARDSON_LUCY:
                richardson_lucy(padded, restored, padded_width, padded_height, sigma,
                                iterations, 1, params->tv_weight);
                break;
            case ALGORITHM_UNSHARP:
                unsharp(padded, restored, padded_width, padded_height, sigma, params->amount);
                break;
            case ALGORITHM_MOTION:
            default:
                motion(padded, restored, padded_width, padded_height, motion_length,
                       motion_angle, params->noise, params->cutoff);
                break;
            }

            for (int row = 0; row < block_height; row++) {
                for (int column = 0; column < block_width; column++) {
                    size_t padded_index = (size_t)(row + padding) * (size_t)padded_width
                                          + (size_t)(column + padding);
                    size_t image_index = (size_t)(origin_y + row) * (size_t)width
                                         + (size_t)(origin_x + column);
                    double detail = restored[padded_index] - luma[image_index];
                    double red = (double)pixels[image_index * 3] / 255.0 + detail;
                    double green = (double)pixels[image_index * 3 + 1] / 255.0 + detail;
                    double blue = (double)pixels[image_index * 3 + 2] / 255.0 + detail;
                    result[image_index * 3] = (unsigned char)(clamp01(red) * 255.0 + 0.5);
                    result[image_index * 3 + 1] = (unsigned char)(clamp01(green) * 255.0 + 0.5);
                    result[image_index * 3 + 2] = (unsigned char)(clamp01(blue) * 255.0 + 0.5);
                }
            }

            free(padded);
            free(restored);
        }
    }

    free(luma);
    return result;
}
