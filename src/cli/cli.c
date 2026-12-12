#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cli/cli.h"
#include "image/blur_detect.h"
#include "image/image.h"
#include "processing/deblur.h"

typedef struct {
    const char *input;
    const char *output;
    Algorithm algorithm;
    DeblurParams params;
    int whole;
    int list_only;
    int has_zone;
    int zone_x;
    int zone_y;
    int zone_width;
    int zone_height;
} CliOptions;

static void print_usage(const char *program)
{
    printf("Usage: %s IMAGE [options]\n", program);
    printf("\nWith no IMAGE the window opens.\n\n");
    printf("  -o, --output PATH       file to write (default: IMAGE-restored.png)\n");
    printf("  -a, --algorithm NAME    wiener, rl, tv, unsharp, motion (default: wiener)\n");
    printf("  -s, --sigma VALUE       blur radius, 0 means detected (default: 0)\n");
    printf("  -i, --iterations N      rounds for rl and tv (default: 25)\n");
    printf("  -n, --noise VALUE       noise floor for wiener and motion (default: 0.03)\n");
    printf("  -c, --cutoff VALUE      high frequency cutoff (default: 0.22)\n");
    printf("  -w, --tv-weight VALUE   smoothing weight for tv (default: 0.02)\n");
    printf("  -m, --amount VALUE      sharpening amount for unsharp (default: 1.5)\n");
    printf("  -l, --length PIXELS     motion length, 0 means estimated (default: 0)\n");
    printf("  -g, --angle DEGREES     motion direction, -1 means detected (default: -1)\n");
    printf("  -z, --zone X,Y,W,H      restore only this rectangle\n");
    printf("      --whole             restore the whole image as one zone\n");
    printf("      --list              print the zones found and write nothing\n");
    printf("  -h, --help              show this message\n");
}

static int option_takes_value(const char *argument)
{
    static const char *options[] = {
        "-o", "--output", "-a", "--algorithm", "-s", "--sigma", "-i", "--iterations",
        "-n", "--noise", "-c", "--cutoff", "-w", "--tv-weight", "-m", "--amount",
        "-l", "--length", "-g", "--angle", "-z", "--zone", NULL
    };
    for (int index = 0; options[index] != NULL; index++)
        if (strcmp(argument, options[index]) == 0)
            return 1;
    return 0;
}

static int parse_algorithm(const char *name, Algorithm *algorithm)
{
    if (strcasecmp(name, "wiener") == 0)
        *algorithm = ALGORITHM_WIENER;
    else if (strcasecmp(name, "rl") == 0 || strcasecmp(name, "richardson-lucy") == 0)
        *algorithm = ALGORITHM_RICHARDSON_LUCY;
    else if (strcasecmp(name, "tv") == 0)
        *algorithm = ALGORITHM_TV_RICHARDSON_LUCY;
    else if (strcasecmp(name, "unsharp") == 0)
        *algorithm = ALGORITHM_UNSHARP;
    else if (strcasecmp(name, "motion") == 0)
        *algorithm = ALGORITHM_MOTION;
    else {
        fprintf(stderr, "Unknown algorithm '%s'.\n", name);
        return 0;
    }
    return 1;
}

static int parse_double(const char *text, double *value)
{
    char *end = NULL;
    double parsed = strtod(text, &end);
    if (end == text || *end != '\0') {
        fprintf(stderr, "Not a number: '%s'.\n", text);
        return 0;
    }
    *value = parsed;
    return 1;
}

static int parse_integer(const char *text, int *value)
{
    char *end = NULL;
    long parsed = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        fprintf(stderr, "Not a whole number: '%s'.\n", text);
        return 0;
    }
    *value = (int)parsed;
    return 1;
}

static char *default_output(const char *input)
{
    const char *base = strrchr(input, '/');
    base = base ? base + 1 : input;
    const char *dot = strrchr(base, '.');
    size_t length = dot ? (size_t)(dot - base) : strlen(base);
    char *result = malloc(length + sizeof("-restored.png"));
    if (!result)
        return NULL;
    memcpy(result, base, length);
    memcpy(result + length, "-restored.png", sizeof("-restored.png"));
    return result;
}

static ZoneList whole_zone(const Image *image, const DeblurParams *params)
{
    ZoneList zones;
    zones.items = malloc(sizeof(BlurZone));
    zones.count = 0;
    if (!zones.items)
        return zones;
    zones.items[0].x = 0;
    zones.items[0].y = 0;
    zones.items[0].width = image->width;
    zones.items[0].height = image->height;
    zones.items[0].sigma = params->sigma > 0.0 ? params->sigma : 3.0;
    zones.count = 1;
    return zones;
}

int cli_run(int argc, char **argv)
{
    CliOptions options;
    memset(&options, 0, sizeof(options));
    options.algorithm = ALGORITHM_WIENER;
    deblur_default_params(options.algorithm, &options.params);

    for (int index = 1; index < argc; index++) {
        const char *argument = argv[index];

        if (strcmp(argument, "-h") == 0 || strcmp(argument, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        if (strcmp(argument, "--list") == 0) {
            options.list_only = 1;
            continue;
        }
        if (strcmp(argument, "--whole") == 0) {
            options.whole = 1;
            continue;
        }
        if (argument[0] != '-' || argument[1] == '\0') {
            if (options.input) {
                fprintf(stderr, "Only one image can be given.\n");
                return 2;
            }
            options.input = argument;
            continue;
        }
        if (!option_takes_value(argument)) {
            fprintf(stderr, "Unknown option '%s'. Use --help.\n", argument);
            return 2;
        }
        if (index + 1 >= argc) {
            fprintf(stderr, "%s needs a value.\n", argument);
            return 2;
        }

        const char *value = argv[++index];
        if (strcmp(argument, "-o") == 0 || strcmp(argument, "--output") == 0) {
            options.output = value;
        } else if (strcmp(argument, "-a") == 0 || strcmp(argument, "--algorithm") == 0) {
            if (!parse_algorithm(value, &options.algorithm))
                return 2;
        } else if (strcmp(argument, "-s") == 0 || strcmp(argument, "--sigma") == 0) {
            if (!parse_double(value, &options.params.sigma))
                return 2;
        } else if (strcmp(argument, "-i") == 0 || strcmp(argument, "--iterations") == 0) {
            if (!parse_integer(value, &options.params.iterations))
                return 2;
        } else if (strcmp(argument, "-n") == 0 || strcmp(argument, "--noise") == 0) {
            if (!parse_double(value, &options.params.noise))
                return 2;
        } else if (strcmp(argument, "-c") == 0 || strcmp(argument, "--cutoff") == 0) {
            if (!parse_double(value, &options.params.cutoff))
                return 2;
        } else if (strcmp(argument, "-w") == 0 || strcmp(argument, "--tv-weight") == 0) {
            if (!parse_double(value, &options.params.tv_weight))
                return 2;
        } else if (strcmp(argument, "-m") == 0 || strcmp(argument, "--amount") == 0) {
            if (!parse_double(value, &options.params.amount))
                return 2;
        } else if (strcmp(argument, "-l") == 0 || strcmp(argument, "--length") == 0) {
            if (!parse_double(value, &options.params.length))
                return 2;
        } else if (strcmp(argument, "-g") == 0 || strcmp(argument, "--angle") == 0) {
            if (!parse_double(value, &options.params.angle))
                return 2;
        } else if (strcmp(argument, "-z") == 0 || strcmp(argument, "--zone") == 0) {
            if (sscanf(value, "%d,%d,%d,%d", &options.zone_x, &options.zone_y,
                       &options.zone_width, &options.zone_height) != 4) {
                fprintf(stderr, "Zone must be X,Y,W,H.\n");
                return 2;
            }
            options.has_zone = 1;
        } else {
            fprintf(stderr, "Unknown option '%s'. Use --help.\n", argument);
            return 2;
        }
    }

    if (!options.input) {
        print_usage(argv[0]);
        return 2;
    }

    Image *image = image_load(options.input);
    if (!image)
        return 1;

    ZoneSelection selection;
    memset(&selection, 0, sizeof(selection));
    if (options.has_zone) {
        selection.enabled = 1;
        selection.x = options.zone_x;
        selection.y = options.zone_y;
        selection.width = options.zone_width;
        selection.height = options.zone_height;
    }

    ZoneList zones = detect_blur_zones(image, selection);
    if (options.whole) {
        zone_list_clear(&zones);
        zones = whole_zone(image, &options.params);
    }

    printf("%d zone(s) for %s (%d x %d)\n", zones.count, options.input,
           image->width, image->height);
    for (int index = 0; index < zones.count; index++) {
        const BlurZone *zone = &zones.items[index];
        printf("  zone %d: %d x %d at (%d, %d), radius %.2f\n", index + 1,
               zone->width, zone->height, zone->x, zone->y, zone->sigma);
    }

    if (zones.count == 0) {
        printf("No blurred zone found.\n");
        zone_list_clear(&zones);
        image_free(image);
        return 1;
    }

    if (options.list_only) {
        zone_list_clear(&zones);
        image_free(image);
        return 0;
    }

    size_t total = (size_t)image->width * (size_t)image->height * 3;
    unsigned char *pixels = malloc(total);
    if (!pixels) {
        fprintf(stderr, "Not enough memory.\n");
        zone_list_clear(&zones);
        image_free(image);
        return 1;
    }
    memcpy(pixels, image->pixels, total);

    for (int index = 0; index < zones.count; index++) {
        const BlurZone *zone = &zones.items[index];
        unsigned char *crop = image_extract_region(pixels, image->width, zone->x, zone->y,
                                                   zone->width, zone->height);
        if (!crop)
            continue;
        DeblurParams params = options.params;
        params.sigma = params.sigma > 0.0 ? params.sigma : zone->sigma;
        unsigned char *restored = deblur_region(crop, zone->width, zone->height,
                                                options.algorithm, &params, NULL);
        if (restored) {
            image_paste_region(pixels, image->width, zone->x, zone->y,
                               zone->width, zone->height, restored);
            free(restored);
        }
        free(crop);
    }

    char *written = options.output ? strdup(options.output) : default_output(options.input);
    if (!written) {
        fprintf(stderr, "Not enough memory.\n");
        free(pixels);
        zone_list_clear(&zones);
        image_free(image);
        return 1;
    }

    Image output;
    output.width = image->width;
    output.height = image->height;
    output.pixels = pixels;
    output.luma = NULL;

    int status = image_save(&output, written);
    if (status == 0)
        printf("Wrote %s with %s\n", written, algorithm_name(options.algorithm));

    free(written);
    free(pixels);
    zone_list_clear(&zones);
    image_free(image);
    return status;
}
