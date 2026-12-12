#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "image/blur_detect.h"

#define TILE 40
#define SAMPLES_PER_TILE 12
#define EDGE_SAMPLES 400
#define MIN_GRADIENT 0.02
#define MIN_CONTRAST 0.035
#define WIDTH_MIN 2.4
#define RELATIVE_FACTOR 1.8
#define MIN_ZONE_TILES 2
#define MAX_ZONES 6
#define COVERAGE_LIMIT 0.6
#define WINDOW 14
#define WIDTH_OFFSET 0.9
#define WIDTH_SCALE 1.8
#define SIGMA_MIN 0.8
#define SIGMA_MAX 4.5
#define MISSING (-1.0)

typedef struct {
    int rows;
    int cols;
    double *widths;
    double *contrast;
} TileMap;

typedef struct {
    int top;
    int bottom;
    int left;
    int right;
    int count;
} Box;

static int compare_double(const void *first, const void *second)
{
    double one = *(const double *)first;
    double other = *(const double *)second;
    if (one < other)
        return -1;
    if (one > other)
        return 1;
    return 0;
}

static double percentile(const double *values, int count, double fraction)
{
    if (count <= 0)
        return 0.0;
    double *copy = malloc(sizeof(double) * (size_t)count);
    if (!copy)
        return values[0];
    memcpy(copy, values, sizeof(double) * (size_t)count);
    qsort(copy, (size_t)count, sizeof(double), compare_double);
    double position = fraction * (double)(count - 1);
    int lower = (int)floor(position);
    int upper = (int)ceil(position);
    double blend = position - (double)lower;
    double result = copy[lower] * (1.0 - blend) + copy[upper] * blend;
    free(copy);
    return result;
}

static double median_of(const double *values, int count)
{
    if (count <= 0)
        return 0.0;
    return percentile(values, count, 0.5);
}

static double width_to_sigma(double width)
{
    double sigma = (width - WIDTH_OFFSET) / WIDTH_SCALE;
    if (sigma < SIGMA_MIN)
        sigma = SIGMA_MIN;
    if (sigma > SIGMA_MAX)
        sigma = SIGMA_MAX;
    return sigma;
}

static double safe_sigma(double sigma)
{
    return sigma < SIGMA_MIN ? SIGMA_MIN : (sigma > SIGMA_MAX ? SIGMA_MAX : sigma);
}

static int profile_width(const double *profile, int size, double *width)
{
    if (size < 7)
        return 0;

    int steepest = 1;
    double best_step = 0.0;
    for (int index = 1; index < size; index++) {
        double step = fabs(profile[index] - profile[index - 1]);
        if (step > best_step) {
            best_step = step;
            steepest = index;
        }
    }
    if (best_step < 0.004)
        return 0;

    double direction = profile[steepest] > profile[steepest - 1] ? 1.0 : -1.0;
    int start = steepest;
    while (start > 1 && (profile[start] - profile[start - 1]) * direction > 0.0)
        start--;
    int end = steepest;
    while (end < size - 1 && (profile[end + 1] - profile[end]) * direction > 0.0)
        end++;
    if (end - start < 2)
        return 0;

    double low = direction * profile[start];
    double span = direction * profile[end] - low;
    if (span < 0.05)
        return 0;

    double lower_level = low + 0.1 * span;
    double upper_level = low + 0.9 * span;
    double lower = -1.0;
    double upper = -1.0;
    for (int index = start; index < end; index++) {
        double first = direction * profile[index];
        double second = direction * profile[index + 1];
        double length = second - first;
        if (length <= 0.0)
            continue;
        if (lower < 0.0 && second >= lower_level && first <= lower_level)
            lower = (double)index + (lower_level - first) / length;
        if (upper < 0.0 && second >= upper_level && first <= upper_level)
            upper = (double)index + (upper_level - first) / length;
    }
    if (lower < 0.0 || upper < 0.0 || upper <= lower)
        return 0;

    *width = upper - lower;
    return 1;
}

static int edge_width(const double *luma, const double *gradient_x, const double *gradient_y,
                      int width, int height, int row, int column, double *width_out)
{
    if (column < WINDOW || row < WINDOW || column >= width - WINDOW || row >= height - WINDOW)
        return 0;

    int size = 2 * WINDOW + 1;
    double profile[2 * WINDOW + 1];
    if (fabs(gradient_x[(size_t)row * (size_t)width + (size_t)column])
        >= fabs(gradient_y[(size_t)row * (size_t)width + (size_t)column])) {
        for (int index = 0; index < size; index++)
            profile[index] = luma[(size_t)row * (size_t)width + (size_t)(column - WINDOW + index)];
    } else {
        for (int index = 0; index < size; index++)
            profile[index] = luma[(size_t)(row - WINDOW + index) * (size_t)width + (size_t)column];
    }
    return profile_width(profile, size, width_out);
}

static double median_edge_width(const double *luma, const double *gradient_x,
                                const double *gradient_y, const double *magnitude,
                                int width, int height)
{
    int count = width * height;
    if (count <= 0)
        return MISSING;

    double *copy = malloc(sizeof(double) * (size_t)count);
    if (!copy)
        return MISSING;
    memcpy(copy, magnitude, sizeof(double) * (size_t)count);
    double peak = percentile(copy, count, 0.97);
    free(copy);
    if (peak < 0.01)
        return MISSING;

    double *measured = malloc(sizeof(double) * (size_t)count);
    if (!measured)
        return MISSING;
    int measured_count = 0;
    int step = 1;
    int candidates = 0;
    for (int index = 0; index < count; index++)
        if (magnitude[index] >= peak)
            candidates++;
    if (candidates > EDGE_SAMPLES)
        step = (candidates + EDGE_SAMPLES - 1) / EDGE_SAMPLES;

    int seen = 0;
    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            size_t index = (size_t)row * (size_t)width + (size_t)column;
            if (magnitude[index] < peak)
                continue;
            if (step > 1 && seen++ % step != 0)
                continue;
            double width_value = 0.0;
            if (edge_width(luma, gradient_x, gradient_y, width, height, row, column, &width_value))
                measured[measured_count++] = width_value;
        }
    }

    double result = MISSING;
    if (measured_count >= 5)
        result = median_of(measured, measured_count);
    free(measured);
    return result;
}

static void build_gradients(const double *luma, int width, int height, double *gradient_x,
                            double *gradient_y, double *magnitude)
{
    for (int row = 0; row < height; row++) {
        for (int column = 0; column < width; column++) {
            size_t index = (size_t)row * (size_t)width + (size_t)column;
            int left = column > 0 ? column - 1 : column;
            int right = column + 1 < width ? column + 1 : column;
            int top = row > 0 ? row - 1 : row;
            int bottom = row + 1 < height ? row + 1 : row;
            double horizontal = (luma[(size_t)row * (size_t)width + (size_t)right]
                                 - luma[(size_t)row * (size_t)width + (size_t)left]) * 0.5;
            double vertical = (luma[(size_t)bottom * (size_t)width + (size_t)column]
                               - luma[(size_t)top * (size_t)width + (size_t)column]) * 0.5;
            gradient_x[index] = horizontal;
            gradient_y[index] = vertical;
            magnitude[index] = hypot(horizontal, vertical);
        }
    }
}

static TileMap build_tile_map(const double *luma, const double *gradient_x,
                              const double *gradient_y, const double *magnitude,
                              int width, int height)
{
    TileMap map;
    map.rows = height / TILE;
    map.cols = width / TILE;
    if (map.rows < 1 || map.cols < 1) {
        map.rows = 0;
        map.cols = 0;
        map.widths = NULL;
        map.contrast = NULL;
        return map;
    }

    size_t tile_count = (size_t)map.rows * (size_t)map.cols;
    map.widths = malloc(sizeof(double) * tile_count);
    map.contrast = malloc(sizeof(double) * tile_count);
    if (!map.widths || !map.contrast) {
        free(map.widths);
        free(map.contrast);
        map.widths = NULL;
        map.contrast = NULL;
        map.rows = 0;
        map.cols = 0;
        return map;
    }

    double *tile_values = malloc(sizeof(double) * TILE * TILE);
    double *tile_sorted = malloc(sizeof(double) * TILE * TILE);
    double *measured = malloc(sizeof(double) * SAMPLES_PER_TILE);
    int *candidates = malloc(sizeof(int) * TILE * TILE);
    if (!tile_values || !tile_sorted || !measured || !candidates) {
        free(tile_values);
        free(tile_sorted);
        free(measured);
        free(candidates);
        free(map.widths);
        free(map.contrast);
        map.widths = NULL;
        map.contrast = NULL;
        map.rows = 0;
        map.cols = 0;
        return map;
    }

    for (int tile_row = 0; tile_row < map.rows; tile_row++) {
        for (int tile_column = 0; tile_column < map.cols; tile_column++) {
            size_t tile_index = (size_t)tile_row * (size_t)map.cols + (size_t)tile_column;
            int origin_y = tile_row * TILE;
            int origin_x = tile_column * TILE;

            double total = 0.0;
            double total_squared = 0.0;
            for (int row = 0; row < TILE; row++) {
                for (int column = 0; column < TILE; column++) {
                    double value = luma[(size_t)(origin_y + row) * (size_t)width
                                        + (size_t)(origin_x + column)];
                    total += value;
                    total_squared += value * value;
                }
            }
            double mean = total / (double)(TILE * TILE);
            double variance = total_squared / (double)(TILE * TILE) - mean * mean;
            double contrast = variance > 0.0 ? sqrt(variance) : 0.0;
            map.contrast[tile_index] = contrast;

            double peak = 0.0;
            for (int row = 0; row < TILE; row++) {
                for (int column = 0; column < TILE; column++) {
                    double value = magnitude[(size_t)(origin_y + row) * (size_t)width
                                             + (size_t)(origin_x + column)];
                    tile_values[row * TILE + column] = value;
                    if (value > peak)
                        peak = value;
                }
            }

            if (contrast < MIN_CONTRAST || peak < MIN_GRADIENT) {
                map.widths[tile_index] = MISSING;
                continue;
            }

            memcpy(tile_sorted, tile_values, sizeof(double) * TILE * TILE);
            double threshold = percentile(tile_sorted, TILE * TILE, 0.9);

            int candidate_count = 0;
            for (int row = 0; row < TILE; row++) {
                for (int column = 0; column < TILE; column++) {
                    if (tile_values[row * TILE + column] >= threshold) {
                        candidates[candidate_count] = row * TILE + column;
                        candidate_count++;
                    }
                }
            }

            int samples = candidate_count < SAMPLES_PER_TILE ? candidate_count : SAMPLES_PER_TILE;
            int measured_count = 0;
            for (int sample = 0; sample < samples; sample++) {
                int pick = samples > 1 ? sample * (candidate_count - 1) / (samples - 1) : 0;
                int local = candidates[pick];
                double width_value = 0.0;
                if (edge_width(luma, gradient_x, gradient_y, width, height,
                               origin_y + local / TILE, origin_x + local % TILE, &width_value))
                    measured[measured_count++] = width_value;
            }

            map.widths[tile_index] = measured_count > 0 ? median_of(measured, measured_count) : MISSING;
        }
    }

    free(tile_values);
    free(tile_sorted);
    free(measured);
    free(candidates);
    return map;
}

static void fill_missing(const TileMap *map, double *target)
{
    memcpy(target, map->widths, sizeof(double) * (size_t)map->rows * (size_t)map->cols);
    double *updated = malloc(sizeof(double) * (size_t)map->rows * (size_t)map->cols);
    if (!updated)
        return;

    for (int round = 0; round < 2; round++) {
        memcpy(updated, target, sizeof(double) * (size_t)map->rows * (size_t)map->cols);
        for (int row = 0; row < map->rows; row++) {
            for (int column = 0; column < map->cols; column++) {
                size_t index = (size_t)row * (size_t)map->cols + (size_t)column;
                if (target[index] != MISSING)
                    continue;
                double neighbours[9];
                int count = 0;
                for (int step_row = -1; step_row <= 1; step_row++) {
                    for (int step_column = -1; step_column <= 1; step_column++) {
                        int check_row = row + step_row;
                        int check_column = column + step_column;
                        if (check_row < 0 || check_row >= map->rows)
                            continue;
                        if (check_column < 0 || check_column >= map->cols)
                            continue;
                        double value = target[(size_t)check_row * (size_t)map->cols + (size_t)check_column];
                        if (value != MISSING)
                            neighbours[count++] = value;
                    }
                }
                if (count > 0)
                    updated[index] = median_of(neighbours, count);
            }
        }
        memcpy(target, updated, sizeof(double) * (size_t)map->rows * (size_t)map->cols);
    }

    free(updated);
}

static int collect_boxes(const char *mask, int rows, int cols, Box **result)
{
    char *visited = calloc((size_t)rows * (size_t)cols, 1);
    int *stack = malloc(sizeof(int) * (size_t)rows * (size_t)cols);
    Box *boxes = malloc(sizeof(Box) * (size_t)rows * (size_t)cols);
    if (!visited || !stack || !boxes) {
        free(visited);
        free(stack);
        free(boxes);
        *result = NULL;
        return 0;
    }

    int count = 0;
    for (int row = 0; row < rows; row++) {
        for (int column = 0; column < cols; column++) {
            size_t index = (size_t)row * (size_t)cols + (size_t)column;
            if (!mask[index] || visited[index])
                continue;

            int top = row;
            int bottom = row;
            int left = column;
            int right = column;
            int size = 0;
            int stack_size = 0;
            stack[stack_size++] = (int)index;
            visited[index] = 1;

            while (stack_size > 0) {
                int current = stack[--stack_size];
                int current_row = current / cols;
                int current_column = current % cols;
                size++;
                if (current_row < top) top = current_row;
                if (current_row > bottom) bottom = current_row;
                if (current_column < left) left = current_column;
                if (current_column > right) right = current_column;

                for (int step_row = -1; step_row <= 1; step_row++) {
                    for (int step_column = -1; step_column <= 1; step_column++) {
                        int check_row = current_row + step_row;
                        int check_column = current_column + step_column;
                        if (check_row < 0 || check_row >= rows)
                            continue;
                        if (check_column < 0 || check_column >= cols)
                            continue;
                        size_t check = (size_t)check_row * (size_t)cols + (size_t)check_column;
                        if (!mask[check] || visited[check])
                            continue;
                        visited[check] = 1;
                        stack[stack_size++] = (int)check;
                    }
                }
            }

            boxes[count].top = top;
            boxes[count].bottom = bottom;
            boxes[count].left = left;
            boxes[count].right = right;
            boxes[count].count = size;
            count++;
        }
    }

    free(visited);
    free(stack);
    *result = boxes;
    return count;
}

static int merge_boxes(Box *boxes, int count)
{
    int merged = 1;
    while (merged) {
        merged = 0;
        for (int first = 0; first < count && !merged; first++) {
            for (int second = first + 1; second < count; second++) {
                const Box *one = &boxes[first];
                Box *other = &boxes[second];
                if (one->top - 1 > other->bottom || other->top - 1 > one->bottom)
                    continue;
                if (one->left - 1 > other->right || other->left - 1 > one->right)
                    continue;
                boxes[first].top = one->top < other->top ? one->top : other->top;
                boxes[first].bottom = one->bottom > other->bottom ? one->bottom : other->bottom;
                boxes[first].left = one->left < other->left ? one->left : other->left;
                boxes[first].right = one->right > other->right ? one->right : other->right;
                boxes[first].count = one->count + other->count;
                memmove(&boxes[second], &boxes[second + 1], sizeof(Box) * (size_t)(count - second - 1));
                count--;
                merged = 1;
                break;
            }
        }
    }
    return count;
}

static int compare_box(const void *first, const void *second)
{
    const Box *one = (const Box *)first;
    const Box *other = (const Box *)second;
    return other->count - one->count;
}

static int compare_zone(const void *first, const void *second)
{
    const BlurZone *one = (const BlurZone *)first;
    const BlurZone *other = (const BlurZone *)second;
    if (one->y != other->y)
        return one->y - other->y;
    return one->x - other->x;
}

static void push_zone(ZoneList *list, int capacity, int x, int y, int width, int height, double sigma)
{
    if (!list->items)
        list->items = calloc((size_t)capacity, sizeof(BlurZone));
    if (!list->items || list->count >= capacity)
        return;
    list->items[list->count].x = x;
    list->items[list->count].y = y;
    list->items[list->count].width = width;
    list->items[list->count].height = height;
    list->items[list->count].sigma = safe_sigma(sigma);
    list->count++;
}

ZoneList detect_blur_zones(const Image *image, ZoneSelection selection)
{
    ZoneList list;
    list.items = NULL;
    list.count = 0;
    if (!image || !image->luma)
        return list;

    int origin_x = 0;
    int origin_y = 0;
    int region_width = image->width;
    int region_height = image->height;

    if (selection.enabled) {
        origin_x = selection.x < 0 ? 0 : selection.x;
        origin_y = selection.y < 0 ? 0 : selection.y;
        if (origin_x > image->width - 2)
            origin_x = image->width - 2;
        if (origin_y > image->height - 2)
            origin_y = image->height - 2;
        region_width = selection.width;
        region_height = selection.height;
        if (region_width > image->width - origin_x)
            region_width = image->width - origin_x;
        if (region_height > image->height - origin_y)
            region_height = image->height - origin_y;
        if (region_width < 4)
            region_width = 4;
        if (region_height < 4)
            region_height = 4;
    }

    size_t region_total = (size_t)region_width * (size_t)region_height;
    double *luma = malloc(sizeof(double) * region_total);
    double *gradient_x = malloc(sizeof(double) * region_total);
    double *gradient_y = malloc(sizeof(double) * region_total);
    double *magnitude = malloc(sizeof(double) * region_total);
    if (!luma || !gradient_x || !gradient_y || !magnitude) {
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    for (int row = 0; row < region_height; row++)
        memcpy(luma + (size_t)row * (size_t)region_width,
               image->luma + (size_t)(origin_y + row) * (size_t)image->width + (size_t)origin_x,
               sizeof(double) * (size_t)region_width);
    build_gradients(luma, region_width, region_height, gradient_x, gradient_y, magnitude);

    if (region_width < 3 * TILE || region_height < 3 * TILE) {
        double measured = median_edge_width(luma, gradient_x, gradient_y, magnitude,
                                            region_width, region_height);
        double sigma = measured == MISSING ? 1.5 : width_to_sigma(measured);
        push_zone(&list, 1, origin_x, origin_y, region_width, region_height, sigma);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    TileMap map = build_tile_map(luma, gradient_x, gradient_y, magnitude, region_width, region_height);
    if (!map.widths || map.rows < 1 || map.cols < 1) {
        free(map.widths);
        free(map.contrast);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    int tile_count = map.rows * map.cols;
    double *measured = malloc(sizeof(double) * (size_t)tile_count);
    int measured_count = 0;
    if (measured) {
        for (int index = 0; index < tile_count; index++)
            if (map.widths[index] != MISSING)
                measured[measured_count++] = map.widths[index];
    }

    if (!measured || measured_count < 4) {
        free(measured);
        free(map.widths);
        free(map.contrast);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    double sharp_reference = percentile(measured, measured_count, 0.2);
    double low_reference = percentile(measured, measured_count, 0.15);
    if (low_reference >= WIDTH_MIN) {
        double sigma = width_to_sigma(median_of(measured, measured_count));
        push_zone(&list, 1, origin_x, origin_y, region_width, region_height, sigma);
        free(measured);
        free(map.widths);
        free(map.contrast);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    double threshold = RELATIVE_FACTOR * sharp_reference;
    if (threshold < WIDTH_MIN)
        threshold = WIDTH_MIN;

    double *filled = malloc(sizeof(double) * (size_t)tile_count);
    char *mask = calloc((size_t)tile_count, 1);
    if (!filled || !mask) {
        free(filled);
        free(mask);
        free(measured);
        free(map.widths);
        free(map.contrast);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    fill_missing(&map, filled);
    int valid_tiles = 0;
    int masked_tiles = 0;
    double *masked_widths = malloc(sizeof(double) * (size_t)tile_count);
    for (int index = 0; index < tile_count; index++) {
        if (filled[index] == MISSING)
            continue;
        valid_tiles++;
        if (filled[index] >= threshold) {
            mask[index] = 1;
            masked_tiles++;
            if (masked_widths)
                masked_widths[masked_tiles - 1] = filled[index];
        }
    }

    double coverage = valid_tiles > 0 ? (double)masked_tiles / (double)valid_tiles : 0.0;
    if (coverage >= COVERAGE_LIMIT && masked_tiles > 0 && masked_widths) {
        double sigma = width_to_sigma(median_of(masked_widths, masked_tiles));
        push_zone(&list, 1, origin_x, origin_y, region_width, region_height, sigma);
        free(masked_widths);
        free(filled);
        free(mask);
        free(measured);
        free(map.widths);
        free(map.contrast);
        free(luma);
        free(gradient_x);
        free(gradient_y);
        free(magnitude);
        return list;
    }

    Box *boxes = NULL;
    int box_count = collect_boxes(mask, map.rows, map.cols, &boxes);
    int kept = 0;
    for (int index = 0; index < box_count; index++) {
        if (boxes[index].count < MIN_ZONE_TILES)
            continue;
        boxes[kept++] = boxes[index];
    }
    box_count = merge_boxes(boxes, kept);
    if (box_count > 0)
        qsort(boxes, (size_t)box_count, sizeof(Box), compare_box);
    if (box_count > MAX_ZONES)
        box_count = MAX_ZONES;

    for (int index = 0; index < box_count; index++) {
        int padding = TILE / 2;
        int zone_x = boxes[index].left * TILE - padding;
        int zone_y = boxes[index].top * TILE - padding;
        int zone_right = (boxes[index].right + 1) * TILE + padding;
        int zone_bottom = (boxes[index].bottom + 1) * TILE + padding;
        if (zone_x < 0)
            zone_x = 0;
        if (zone_y < 0)
            zone_y = 0;
        if (zone_right > region_width)
            zone_right = region_width;
        if (zone_bottom > region_height)
            zone_bottom = region_height;

        double *zone_values = malloc(sizeof(double) * (size_t)tile_count);
        int zone_value_count = 0;
        if (zone_values) {
            for (int row = boxes[index].top; row <= boxes[index].bottom; row++) {
                for (int column = boxes[index].left; column <= boxes[index].right; column++) {
                    double value = filled[(size_t)row * (size_t)map.cols + (size_t)column];
                    if (value != MISSING)
                        zone_values[zone_value_count++] = value;
                }
            }
        }
        double sigma = zone_value_count > 0 ? width_to_sigma(median_of(zone_values, zone_value_count)) : 1.5;
        free(zone_values);

        push_zone(&list, MAX_ZONES, origin_x + zone_x, origin_y + zone_y,
                  zone_right - zone_x, zone_bottom - zone_y, sigma);
    }

    if (list.items && list.count > 1)
        qsort(list.items, (size_t)list.count, sizeof(BlurZone), compare_zone);

    free(boxes);
    free(masked_widths);
    free(filled);
    free(mask);
    free(measured);
    free(map.widths);
    free(map.contrast);
    free(luma);
    free(gradient_x);
    free(gradient_y);
    free(magnitude);
    return list;
}

void zone_list_clear(ZoneList *list)
{
    if (!list)
        return;
    free(list->items);
    list->items = NULL;
    list->count = 0;
}
