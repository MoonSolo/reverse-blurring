#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "processing/fft.h"

static void fft_line(double *real, double *imag, int length, int stride, int inverse)
{
    for (int i = 1, j = 0; i < length; i++) {
        int bit = length >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            double temporary = real[i * stride];
            real[i * stride] = real[j * stride];
            real[j * stride] = temporary;
            temporary = imag[i * stride];
            imag[i * stride] = imag[j * stride];
            imag[j * stride] = temporary;
        }
    }

    for (int size = 2; size <= length; size <<= 1) {
        double angle = 2.0 * M_PI / (double)size * (inverse ? 1.0 : -1.0);
        double step_real = cos(angle);
        double step_imag = sin(angle);
        int half = size >> 1;
        for (int start = 0; start < length; start += size) {
            double factor_real = 1.0;
            double factor_imag = 0.0;
            for (int offset = 0; offset < half; offset++) {
                int first = (start + offset) * stride;
                int second = (start + offset + half) * stride;
                double product_real = real[second] * factor_real - imag[second] * factor_imag;
                double product_imag = real[second] * factor_imag + imag[second] * factor_real;
                real[second] = real[first] - product_real;
                imag[second] = imag[first] - product_imag;
                real[first] += product_real;
                imag[first] += product_imag;
                double next_real = factor_real * step_real - factor_imag * step_imag;
                factor_imag = factor_real * step_imag + factor_imag * step_real;
                factor_real = next_real;
            }
        }
    }

    if (inverse) {
        double scale = 1.0 / (double)length;
        for (int i = 0; i < length; i++) {
            real[i * stride] *= scale;
            imag[i * stride] *= scale;
        }
    }
}

void fft_2d(double *real, double *imag, int width, int height, int inverse)
{
    if (width <= 0 || height <= 0)
        return;

    int largest = width > height ? width : height;
    double *line_real = malloc(sizeof(double) * (size_t)largest);
    double *line_imag = malloc(sizeof(double) * (size_t)largest);
    if (!line_real || !line_imag) {
        free(line_real);
        free(line_imag);
        return;
    }

    for (int row = 0; row < height; row++) {
        double *target_real = real + (size_t)row * (size_t)width;
        double *target_imag = imag + (size_t)row * (size_t)width;
        memcpy(line_real, target_real, sizeof(double) * (size_t)width);
        memcpy(line_imag, target_imag, sizeof(double) * (size_t)width);
        fft_line(line_real, line_imag, width, 1, inverse);
        memcpy(target_real, line_real, sizeof(double) * (size_t)width);
        memcpy(target_imag, line_imag, sizeof(double) * (size_t)width);
    }

    for (int column = 0; column < width; column++) {
        for (int row = 0; row < height; row++) {
            line_real[row] = real[(size_t)row * (size_t)width + column];
            line_imag[row] = imag[(size_t)row * (size_t)width + column];
        }
        fft_line(line_real, line_imag, height, 1, inverse);
        for (int row = 0; row < height; row++) {
            real[(size_t)row * (size_t)width + column] = line_real[row];
            imag[(size_t)row * (size_t)width + column] = line_imag[row];
        }
    }

    free(line_real);
    free(line_imag);
}
