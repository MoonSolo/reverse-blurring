#include <gtk/gtk.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gui/gui.h"
#include "image/blur_detect.h"
#include "image/image.h"
#include "processing/deblur.h"

#define BACKGROUND_RED 0.12
#define BACKGROUND_GREEN 0.12
#define BACKGROUND_BLUE 0.12
#define ZONE_RED 1.0
#define ZONE_GREEN 0.23
#define ZONE_BLUE 0.19
#define SELECTION_RED 0.20
#define SELECTION_GREEN 0.82
#define SELECTION_BLUE 0.35
#define MINIMUM_SELECTION 8

typedef struct {
    GtkWidget *window;
    GtkWidget *canvas;
    GtkWidget *zone_strip;
    GtkWidget *result_areas[ALGORITHM_COUNT];
    GtkWidget *process_button;
    GtkWidget *open_button;
    GtkWidget *select_button;
    GtkWidget *status_label;
    GtkWidget *paned;

    Image *image;
    GdkPixbuf *base;
    ZoneList zones;
    DeblurParams params[ALGORITHM_COUNT];
    MotionReport motion;
    unsigned char *results[ALGORITHM_COUNT];
    int result_width;
    int result_height;

    int has_selection;
    int selection_x;
    int selection_y;
    int selection_width;
    int selection_height;
    int selecting;
    int dragging;
    int drag_origin_x;
    int drag_origin_y;

    double zoom;
    double view_scale;
    double view_offset_x;
    double view_offset_y;
    int busy;
} AppContext;

typedef struct {
    AppContext *context;
    Image *image;
    ZoneSelection selection;
    DeblurParams params[ALGORITHM_COUNT];
} Job;

typedef struct {
    AppContext *context;
    ZoneList zones;
    MotionReport motion;
    unsigned char *images[ALGORITHM_COUNT];
    int width;
    int height;
} Outcome;

typedef struct {
    AppContext *context;
    GtkWidget *window;
    unsigned char *pixels;
    GdkPixbuf *pixbuf;
    int width;
    int height;
    int algorithm;
} Viewer;

static void start_processing(AppContext *context);

static void set_status(AppContext *context, const char *message)
{
    gtk_label_set_text(GTK_LABEL(context->status_label), message);
}

static void clear_container(GtkWidget *container)
{
    GList *children = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList *item = children; item != NULL; item = item->next)
        gtk_widget_destroy(GTK_WIDGET(item->data));
    g_list_free(children);
}

static GdkPixbuf *scale_to_fit(GdkPixbuf *pixbuf, int maximum_width, int maximum_height)
{
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    double scale = fmin((double)maximum_width / (double)width,
                        (double)maximum_height / (double)height);
    if (scale > 1.0)
        scale = 1.0;
    int target_width = (int)((double)width * scale);
    int target_height = (int)((double)height * scale);
    if (target_width < 1)
        target_width = 1;
    if (target_height < 1)
        target_height = 1;
    return gdk_pixbuf_scale_simple(pixbuf, target_width, target_height, GDK_INTERP_BILINEAR);
}

static void view_geometry(AppContext *context, int width, int height,
                          double *scale, double *offset_x, double *offset_y)
{
    double fit = fmin((double)width / (double)context->image->width,
                      (double)height / (double)context->image->height);
    *scale = fit * context->zoom;
    *offset_x = ((double)width - (double)context->image->width * (*scale)) / 2.0;
    *offset_y = ((double)height - (double)context->image->height * (*scale)) / 2.0;
}

static void canvas_to_image(AppContext *context, double canvas_x, double canvas_y,
                            int *image_x, int *image_y)
{
    double scale = context->view_scale > 0.0 ? context->view_scale : 1.0;
    double x = (canvas_x - context->view_offset_x) / scale;
    double y = (canvas_y - context->view_offset_y) / scale;
    if (x < 0.0)
        x = 0.0;
    if (y < 0.0)
        y = 0.0;
    if (x > (double)context->image->width)
        x = (double)context->image->width;
    if (y > (double)context->image->height)
        y = (double)context->image->height;
    *image_x = (int)lround(x);
    *image_y = (int)lround(y);
}

static void draw_motion_arrow(cairo_t *cr, double center_x, double center_y,
                              double angle, double length)
{
    const double pi = 3.14159265358979323846;
    double radians = angle * pi / 180.0;
    double reach = length * 1.2;
    if (reach < 24.0)
        reach = 24.0;
    double half = reach / 2.0;
    double head = reach * 0.25;
    if (head < 5.0)
        head = 5.0;
    double head_angle = pi / 7.0;

    double start_x = center_x - cos(radians) * half;
    double start_y = center_y - sin(radians) * half;
    double end_x = center_x + cos(radians) * half;
    double end_y = center_y + sin(radians) * half;

    cairo_set_source_rgba(cr, 1.0, 0.85, 0.2, 0.75);
    cairo_set_line_width(cr, 3.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, start_x, start_y);
    cairo_line_to(cr, end_x, end_y);
    cairo_stroke(cr);

    for (int side = -1; side <= 1; side += 2) {
        double barb = radians + pi + (double)side * head_angle;
        cairo_move_to(cr, end_x, end_y);
        cairo_line_to(cr, end_x + cos(barb) * head, end_y + sin(barb) * head);
        cairo_stroke(cr);
    }
}

static gboolean on_canvas_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    AppContext *context = data;
    GtkAllocation allocation;
    gtk_widget_get_allocation(widget, &allocation);

    cairo_set_source_rgb(cr, BACKGROUND_RED, BACKGROUND_GREEN, BACKGROUND_BLUE);
    cairo_paint(cr);

    if (!context->image || !context->base) {
        cairo_text_extents_t extents;
        const char *message = "Open an image to start";
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 13.0);
        cairo_text_extents(cr, message, &extents);
        cairo_set_source_rgb(cr, 0.55, 0.55, 0.55);
        cairo_move_to(cr, ((double)allocation.width - extents.width) / 2.0,
                      (double)allocation.height / 2.0);
        cairo_show_text(cr, message);
        return TRUE;
    }

    double scale = 1.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
    view_geometry(context, allocation.width, allocation.height, &scale, &offset_x, &offset_y);
    context->view_scale = scale;
    context->view_offset_x = offset_x;
    context->view_offset_y = offset_y;

    cairo_save(cr);
    cairo_translate(cr, offset_x, offset_y);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, context->base, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11.0);
    for (int index = 0; index < context->zones.count; index++) {
        const BlurZone *zone = &context->zones.items[index];
        double left = offset_x + (double)zone->x * scale;
        double top = offset_y + (double)zone->y * scale;
        double right = left + (double)zone->width * scale;
        double bottom = top + (double)zone->height * scale;
        char label[64];
        cairo_set_source_rgb(cr, ZONE_RED, ZONE_GREEN, ZONE_BLUE);
        cairo_set_line_width(cr, 2.0);
        cairo_rectangle(cr, left, top, right - left, bottom - top);
        cairo_stroke(cr);
        g_snprintf(label, sizeof(label), "zone %d  sigma %.1f", index + 1, zone->sigma);
        cairo_move_to(cr, left + 6.0, top + 15.0);
        cairo_show_text(cr, label);
    }

    if (context->has_selection) {
        double left = offset_x + (double)context->selection_x * scale;
        double top = offset_y + (double)context->selection_y * scale;
        double right = left + (double)context->selection_width * scale;
        double bottom = top + (double)context->selection_height * scale;
        const double dashes[2] = { 6.0, 4.0 };
        cairo_set_source_rgb(cr, SELECTION_RED, SELECTION_GREEN, SELECTION_BLUE);
        cairo_set_line_width(cr, 2.0);
        cairo_set_dash(cr, dashes, 2, 0.0);
        cairo_rectangle(cr, left, top, right - left, bottom - top);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0.0);
    }

    return TRUE;
}

static gboolean on_canvas_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    AppContext *context = data;
    (void)widget;
    if (!context->selecting || !context->image || context->busy)
        return FALSE;
    if (event->button != 1)
        return FALSE;
    canvas_to_image(context, event->x, event->y, &context->drag_origin_x, &context->drag_origin_y);
    context->has_selection = 0;
    context->dragging = 1;
    return TRUE;
}

static gboolean on_canvas_motion(GtkWidget *widget, GdkEventMotion *event, gpointer data)
{
    AppContext *context = data;
    (void)widget;
    if (!context->dragging || !context->image)
        return FALSE;
    {
        int current_x = 0;
        int current_y = 0;
        canvas_to_image(context, event->x, event->y, &current_x, &current_y);
        int left = context->drag_origin_x < current_x ? context->drag_origin_x : current_x;
        int top = context->drag_origin_y < current_y ? context->drag_origin_y : current_y;
        int right = context->drag_origin_x > current_x ? context->drag_origin_x : current_x;
        int bottom = context->drag_origin_y > current_y ? context->drag_origin_y : current_y;
        context->selection_x = left;
        context->selection_y = top;
        context->selection_width = right - left;
        context->selection_height = bottom - top;
        if (context->selection_width < 1)
            context->selection_width = 1;
        if (context->selection_height < 1)
            context->selection_height = 1;
        context->has_selection = 1;
        gtk_widget_queue_draw(context->canvas);
    }
    return TRUE;
}

static gboolean on_canvas_release(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    AppContext *context = data;
    (void)widget;
    (void)event;
    if (!context->dragging)
        return FALSE;
    context->dragging = 0;
    if (!context->selecting)
        return FALSE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(context->select_button), FALSE);
    context->selecting = 0;
    if (context->has_selection
        && (context->selection_width < MINIMUM_SELECTION
            || context->selection_height < MINIMUM_SELECTION)) {
        context->has_selection = 0;
        set_status(context, "Zone too small, ignored.");
    } else if (context->has_selection) {
        char message[128];
        g_snprintf(message, sizeof(message), "Zone selected: %d x %d at (%d, %d). Press Process.",
                   context->selection_width, context->selection_height,
                   context->selection_x, context->selection_y);
        set_status(context, message);
    }
    gtk_widget_queue_draw(context->canvas);
    return TRUE;
}

static gboolean on_result_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    AppContext *context = data;
    int algorithm = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "algorithm"));
    GtkAllocation allocation;
    gtk_widget_get_allocation(widget, &allocation);

    cairo_set_source_rgb(cr, BACKGROUND_RED, BACKGROUND_GREEN, BACKGROUND_BLUE);
    cairo_paint(cr);

    unsigned char *pixels = (algorithm >= 0 && algorithm < ALGORITHM_COUNT)
                                ? context->results[algorithm]
                                : NULL;
    if (!pixels || context->result_width < 1 || context->result_height < 1) {
        cairo_text_extents_t extents;
        const char *message = "No result yet";
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.0);
        cairo_text_extents(cr, message, &extents);
        cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
        cairo_move_to(cr, ((double)allocation.width - extents.width) / 2.0,
                      (double)allocation.height / 2.0);
        cairo_show_text(cr, message);
        return TRUE;
    }

    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_data(
        pixels,
        GDK_COLORSPACE_RGB,
        FALSE,
        8,
        context->result_width,
        context->result_height,
        context->result_width * 3,
        NULL,
        NULL);
    if (!pixbuf)
        return TRUE;

    double scale = fmin((double)allocation.width / (double)context->result_width,
                        (double)allocation.height / (double)context->result_height);
    double offset_x = ((double)allocation.width - (double)context->result_width * scale) / 2.0;
    double offset_y = ((double)allocation.height - (double)context->result_height * scale) / 2.0;
    cairo_save(cr);
    cairo_translate(cr, offset_x, offset_y);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, pixbuf, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);

    if (algorithm == ALGORITHM_MOTION) {
        char caption[96];
        draw_motion_arrow(cr,
                          offset_x + (double)context->result_width * scale / 2.0,
                          offset_y + (double)context->result_height * scale / 2.0,
                          context->motion.angle, context->motion.length * scale);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.0);
        g_snprintf(caption, sizeof(caption), "motion %.0f deg, length %d px",
                   context->motion.angle, (int)context->motion.length);
        cairo_set_source_rgba(cr, 1.0, 0.85, 0.2, 0.9);
        cairo_move_to(cr, offset_x + 8.0, offset_y + 16.0);
        cairo_show_text(cr, caption);
    }

    g_object_unref(pixbuf);
    return TRUE;
}

typedef struct {
    AppContext *context;
    int algorithm;
    GtkWidget *sigma;
    GtkWidget *iterations;
    GtkWidget *noise;
    GtkWidget *cutoff;
    GtkWidget *tv_weight;
    GtkWidget *amount;
    GtkWidget *detect;
    GtkWidget *angle;
    GtkWidget *length;
} SettingsDialog;

static void on_viewer_destroy(GtkWidget *widget, gpointer data)
{
    Viewer *viewer = data;
    (void)widget;
    if (viewer->pixbuf)
        g_object_unref(viewer->pixbuf);
    viewer->pixbuf = NULL;
    free(viewer->pixels);
    viewer->pixels = NULL;
    g_free(viewer);
}

static gboolean on_viewer_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    Viewer *viewer = data;
    (void)widget;
    if (event->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(viewer->window);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_viewer_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    Viewer *viewer = data;
    GtkAllocation allocation;
    gtk_widget_get_allocation(widget, &allocation);

    cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    if (!viewer->pixbuf || viewer->width < 1 || viewer->height < 1)
        return TRUE;

    double scale = fmin((double)allocation.width / (double)viewer->width,
                        (double)allocation.height / (double)viewer->height);
    double offset_x = ((double)allocation.width - (double)viewer->width * scale) / 2.0;
    double offset_y = ((double)allocation.height - (double)viewer->height * scale) / 2.0;
    cairo_save(cr);
    cairo_translate(cr, offset_x, offset_y);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, viewer->pixbuf, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);

    if (viewer->algorithm == ALGORITHM_MOTION) {
        char caption[96];
        draw_motion_arrow(cr,
                          offset_x + (double)viewer->width * scale / 2.0,
                          offset_y + (double)viewer->height * scale / 2.0,
                          viewer->context->motion.angle,
                          viewer->context->motion.length * scale);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 13.0);
        g_snprintf(caption, sizeof(caption), "motion %.0f deg, length %d px",
                   viewer->context->motion.angle, (int)viewer->context->motion.length);
        cairo_set_source_rgba(cr, 1.0, 0.85, 0.2, 0.9);
        cairo_move_to(cr, offset_x + 12.0, offset_y + 22.0);
        cairo_show_text(cr, caption);
    }
    return TRUE;
}

static int save_png(const unsigned char *pixels, int width, int height, const char *path)
{
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_data(pixels, GDK_COLORSPACE_RGB, FALSE, 8,
                                                 width, height, width * 3, NULL, NULL);
    if (!pixbuf)
        return 0;
    GError *error = NULL;
    gboolean saved = gdk_pixbuf_save(pixbuf, path, "png", &error, NULL);
    if (error)
        g_error_free(error);
    g_object_unref(pixbuf);
    return saved ? 1 : 0;
}

static char *with_png_suffix(const char *path)
{
    size_t length = strlen(path);
    if (length >= 4 && g_ascii_strcasecmp(path + length - 4, ".png") == 0)
        return g_strdup(path);
    return g_strconcat(path, ".png", NULL);
}

static void on_viewer_export(GtkButton *button, gpointer data)
{
    Viewer *viewer = data;
    (void)button;

    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Export image", GTK_WINDOW(viewer->window), GTK_FILE_CHOOSER_ACTION_SAVE,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);

    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "PNG images");
    gtk_file_filter_add_pattern(filter, "*.png");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

    char name[128];
    g_snprintf(name, sizeof(name), "reverse-blurring-%d.png", viewer->algorithm + 1);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), name);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *chosen = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (chosen) {
            char *path = with_png_suffix(chosen);
            if (save_png(viewer->pixels, viewer->width, viewer->height, path)) {
                char message[512];
                const char *base = strrchr(path, '/');
                base = base ? base + 1 : path;
                g_snprintf(message, sizeof(message), "Saved %s.", base);
                set_status(viewer->context, message);
            } else {
                set_status(viewer->context, "Cannot save this image.");
            }
            g_free(path);
            g_free(chosen);
        }
    }
    gtk_widget_destroy(dialog);
}

static void on_viewer_close(GtkButton *button, gpointer data)
{
    Viewer *viewer = data;
    (void)button;
    gtk_widget_destroy(viewer->window);
}

static void open_viewer(AppContext *context, int algorithm)
{
    if (algorithm < 0 || algorithm >= ALGORITHM_COUNT || !context->results[algorithm]
        || context->result_width < 1 || context->result_height < 1) {
        set_status(context, "No result to show yet.");
        return;
    }

    Viewer *viewer = g_new0(Viewer, 1);
    viewer->context = context;
    viewer->algorithm = algorithm;
    viewer->width = context->result_width;
    viewer->height = context->result_height;
    size_t total = (size_t)viewer->width * (size_t)viewer->height * 3;
    viewer->pixels = malloc(total);
    if (!viewer->pixels) {
        g_free(viewer);
        set_status(context, "Not enough memory to open this image.");
        return;
    }
    memcpy(viewer->pixels, context->results[algorithm], total);
    viewer->pixbuf = gdk_pixbuf_new_from_data(viewer->pixels, GDK_COLORSPACE_RGB, FALSE, 8,
                                              viewer->width, viewer->height,
                                              viewer->width * 3, NULL, NULL);

    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    viewer->window = window;
    gtk_window_set_title(GTK_WINDOW(window), algorithm_name((Algorithm)algorithm));
    gtk_window_set_default_size(GTK_WINDOW(window), 1200, 850);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(root), 6);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);

    char title[160];
    g_snprintf(title, sizeof(title), "%s  (%d x %d)",
               algorithm_name((Algorithm)algorithm), viewer->width, viewer->height);
    GtkWidget *label = gtk_label_new(title);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(bar), label, TRUE, TRUE, 0);

    GtkWidget *close_button = gtk_button_new_with_label("Close");
    g_signal_connect(close_button, "clicked", G_CALLBACK(on_viewer_close), viewer);
    gtk_box_pack_end(GTK_BOX(bar), close_button, FALSE, FALSE, 0);

    GtkWidget *export_button = gtk_button_new_with_label("Export");
    g_signal_connect(export_button, "clicked", G_CALLBACK(on_viewer_export), viewer);
    gtk_box_pack_end(GTK_BOX(bar), export_button, FALSE, FALSE, 0);

    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(area, TRUE);
    gtk_widget_set_vexpand(area, TRUE);
    g_signal_connect(area, "draw", G_CALLBACK(on_viewer_draw), viewer);

    gtk_box_pack_start(GTK_BOX(root), bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), area, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(window), root);
    g_signal_connect(window, "destroy", G_CALLBACK(on_viewer_destroy), viewer);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_viewer_key), viewer);
    gtk_widget_show_all(window);
    gtk_window_fullscreen(GTK_WINDOW(window));
    set_status(context, "Click Esc or Close to leave the full screen view.");
}

static gboolean on_result_pressed(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    AppContext *context = data;
    if (event->button != 1)
        return FALSE;
    int algorithm = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "algorithm"));
    open_viewer(context, algorithm);
    return TRUE;
}

static GtkWidget *add_spin(GtkGrid *grid, int row, const char *label,
                           double minimum, double maximum, double step,
                           double value, int digits)
{
    GtkWidget *title = gtk_label_new(label);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    GtkWidget *spin = gtk_spin_button_new_with_range(minimum, maximum, step);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), digits);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), value);
    gtk_grid_attach(grid, title, 0, row, 1, 1);
    gtk_grid_attach(grid, spin, 1, row, 1, 1);
    return spin;
}

static void on_detect_toggled(GtkToggleButton *button, gpointer data)
{
    GtkWidget *angle = data;
    gtk_widget_set_sensitive(angle, !gtk_toggle_button_get_active(button));
}

static void on_settings_clicked(GtkButton *button, gpointer data)
{
    AppContext *context = data;
    int algorithm = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "algorithm"));
    if (algorithm < 0 || algorithm >= ALGORITHM_COUNT)
        return;

    SettingsDialog *settings = g_new0(SettingsDialog, 1);
    settings->context = context;
    settings->algorithm = algorithm;
    const DeblurParams *current = &context->params[algorithm];

    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        algorithm_name((Algorithm)algorithm), GTK_WINDOW(context->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(content), 12);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_add(GTK_CONTAINER(content), grid);

    int row = 0;
    settings->sigma = add_spin(GTK_GRID(grid), row++, "Blur radius (0 = detected)",
                               0.0, 12.0, 0.1, current->sigma, 2);
    if (algorithm == ALGORITHM_WIENER) {
        settings->noise = add_spin(GTK_GRID(grid), row++, "Noise floor",
                                   0.001, 0.5, 0.005, current->noise, 3);
        settings->cutoff = add_spin(GTK_GRID(grid), row++, "High frequency cutoff",
                                    0.05, 1.0, 0.01, current->cutoff, 2);
    } else if (algorithm == ALGORITHM_UNSHARP) {
        settings->amount = add_spin(GTK_GRID(grid), row++, "Sharpening amount",
                                    0.1, 5.0, 0.1, current->amount, 2);
    } else if (algorithm == ALGORITHM_MOTION) {
        settings->length = add_spin(GTK_GRID(grid), row++, "Motion length in pixels (0 = estimated)",
                                    0, 60, 1, current->length, 0);
        settings->angle = add_spin(GTK_GRID(grid), row++, "Direction in degrees",
                                   0, 180, 1, current->angle >= 0.0 ? current->angle : 0.0, 0);
        settings->detect = gtk_check_button_new_with_label("Detect the direction automatically");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(settings->detect), current->angle < 0.0);
        gtk_widget_set_sensitive(settings->angle, current->angle >= 0.0);
        g_signal_connect(settings->detect, "toggled", G_CALLBACK(on_detect_toggled), settings->angle);
        gtk_grid_attach(GTK_GRID(grid), settings->detect, 0, row++, 2, 1);
    } else {
        settings->iterations = add_spin(GTK_GRID(grid), row++, "Iterations",
                                        1, 120, 1, current->iterations, 0);
        if (algorithm == ALGORITHM_TV_RICHARDSON_LUCY)
            settings->tv_weight = add_spin(GTK_GRID(grid), row++, "Smoothing weight",
                                           0.001, 0.2, 0.005, current->tv_weight, 3);
    }

    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        DeblurParams *params = &context->params[algorithm];
        params->sigma = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->sigma));
        if (settings->iterations)
            params->iterations = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(settings->iterations));
        if (settings->noise)
            params->noise = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->noise));
        if (settings->cutoff)
            params->cutoff = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->cutoff));
        if (settings->tv_weight)
            params->tv_weight = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->tv_weight));
        if (settings->amount)
            params->amount = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->amount));
        if (settings->length)
            params->length = gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->length));
        if (settings->angle)
            params->angle = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(settings->detect))
                                ? -1.0
                                : gtk_spin_button_get_value(GTK_SPIN_BUTTON(settings->angle));
        gtk_widget_destroy(dialog);
        g_free(settings);
        start_processing(context);
        return;
    }
    gtk_widget_destroy(dialog);
    g_free(settings);
}

static void refresh_zone_strip(AppContext *context)
{
    clear_container(context->zone_strip);
    if (!context->base)
        return;

    for (int index = 0; index < context->zones.count; index++) {
        const BlurZone *zone = &context->zones.items[index];
        GtkWidget *frame = gtk_frame_new(NULL);
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_container_set_border_width(GTK_CONTAINER(box), 3);

        GdkPixbuf *area = gdk_pixbuf_new_subpixbuf(context->base, zone->x, zone->y,
                                                   zone->width, zone->height);
        if (area) {
            GdkPixbuf *thumbnail = scale_to_fit(area, 150, 78);
            if (thumbnail) {
                GtkWidget *picture = gtk_image_new_from_pixbuf(thumbnail);
                gtk_box_pack_start(GTK_BOX(box), picture, FALSE, FALSE, 0);
                g_object_unref(thumbnail);
            }
            g_object_unref(area);
        }

        char label[64];
        g_snprintf(label, sizeof(label), "zone %d  sigma %.1f", index + 1, zone->sigma);
        GtkWidget *caption = gtk_label_new(label);
        gtk_widget_set_name(caption, "zone-caption");
        gtk_box_pack_start(GTK_BOX(box), caption, FALSE, FALSE, 0);

        gtk_container_add(GTK_CONTAINER(frame), box);
        gtk_box_pack_start(GTK_BOX(context->zone_strip), frame, FALSE, FALSE, 6);
    }

    gtk_widget_show_all(context->zone_strip);
}

static void release_results(AppContext *context)
{
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++) {
        free(context->results[algorithm]);
        context->results[algorithm] = NULL;
    }
}

static gboolean apply_outcome(gpointer data)
{
    Outcome *outcome = data;
    AppContext *context = outcome->context;

    zone_list_clear(&context->zones);
    context->zones = outcome->zones;
    outcome->zones.items = NULL;
    outcome->zones.count = 0;

    release_results(context);
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++)
        context->results[algorithm] = outcome->images[algorithm];
    context->result_width = outcome->width;
    context->result_height = outcome->height;
    context->motion = outcome->motion;

    g_free(outcome);
    context->busy = 0;
    gtk_widget_set_sensitive(context->process_button, TRUE);
    gtk_widget_set_sensitive(context->open_button, TRUE);

    refresh_zone_strip(context);
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++)
        gtk_widget_queue_draw(context->result_areas[algorithm]);
    gtk_widget_queue_draw(context->canvas);

    if (context->zones.count == 0) {
        set_status(context, "No blurred zone found. Select a zone or try another image.");
    } else {
        char message[128];
        g_snprintf(message, sizeof(message),
                   "%d blurred zone(s) processed with %d algorithms.",
                   context->zones.count, ALGORITHM_COUNT);
        set_status(context, message);
    }
    return G_SOURCE_REMOVE;
}

static gpointer work(gpointer data)
{
    Job *job = data;
    Outcome *outcome = g_new0(Outcome, 1);
    outcome->context = job->context;
    outcome->width = job->image->width;
    outcome->height = job->image->height;
    outcome->zones = detect_blur_zones(job->image, job->selection);

    size_t total = (size_t)job->image->width * (size_t)job->image->height * 3;
    MotionReport report = outcome->motion;
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++) {
        unsigned char *pixels = malloc(total);
        if (!pixels)
            continue;
        memcpy(pixels, job->image->pixels, total);

        for (int index = 0; index < outcome->zones.count; index++) {
            const BlurZone *zone = &outcome->zones.items[index];
            unsigned char *crop = image_extract_region(pixels, job->image->width, zone->x,
                                                       zone->y, zone->width, zone->height);
            if (!crop)
                continue;
            DeblurParams parameters = job->params[algorithm];
            parameters.sigma = parameters.sigma > 0.0 ? parameters.sigma : zone->sigma;
            MotionReport zone_report;
            unsigned char *restored = deblur_region(crop, zone->width, zone->height,
                                                    (Algorithm)algorithm, &parameters,
                                                    &zone_report);
            if (index == 0 && algorithm == ALGORITHM_MOTION)
                report = zone_report;
            if (restored) {
                image_paste_region(pixels, job->image->width, zone->x, zone->y,
                                   zone->width, zone->height, restored);
                free(restored);
            }
            free(crop);
        }
        outcome->images[algorithm] = pixels;
    }

    outcome->motion = report;
    g_free(job);
    g_idle_add(apply_outcome, outcome);
    return NULL;
}

static void start_processing(AppContext *context)
{
    if (!context->image || context->busy)
        return;

    Job *job = g_new0(Job, 1);
    job->context = context;
    job->image = context->image;
    job->selection.enabled = context->has_selection;
    job->selection.x = context->selection_x;
    job->selection.y = context->selection_y;
    job->selection.width = context->selection_width;
    job->selection.height = context->selection_height;
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++)
        job->params[algorithm] = context->params[algorithm];

    context->busy = 1;
    gtk_widget_set_sensitive(context->process_button, FALSE);
    gtk_widget_set_sensitive(context->open_button, FALSE);
    set_status(context, "Detecting blurred zones...");

    GThread *thread = g_thread_new("reverse-blurring", work, job);
    if (!thread) {
        g_free(job);
        context->busy = 0;
        gtk_widget_set_sensitive(context->process_button, TRUE);
        gtk_widget_set_sensitive(context->open_button, TRUE);
        set_status(context, "Cannot start the processing thread.");
        return;
    }
    g_thread_unref(thread);
}

static void on_process_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    start_processing(data);
}

static void load_image(AppContext *context, const char *path)
{
    Image *image = image_load(path);
    if (!image) {
        set_status(context, "Cannot open this image.");
        return;
    }

    if (context->base) {
        g_object_unref(context->base);
        context->base = NULL;
    }
    image_free(context->image);
    context->image = image;
    context->base = gdk_pixbuf_new_from_data(
        image->pixels,
        GDK_COLORSPACE_RGB,
        FALSE,
        8,
        image->width,
        image->height,
        image->width * 3,
        NULL,
        NULL);

    zone_list_clear(&context->zones);
    release_results(context);
    context->has_selection = 0;
    context->selecting = 0;
    context->zoom = 1.0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(context->select_button), FALSE);

    refresh_zone_strip(context);
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++)
        gtk_widget_queue_draw(context->result_areas[algorithm]);
    gtk_widget_queue_draw(context->canvas);

    char message[512];
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    g_snprintf(message, sizeof(message),
               "Loaded %s (%d x %d). Press Process to detect blurred zones.",
               name, image->width, image->height);
    set_status(context, message);
}

static void on_open_clicked(GtkButton *button, gpointer data)
{
    AppContext *context = data;
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Open image",
        GTK_WINDOW(context->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Open", GTK_RESPONSE_ACCEPT,
        NULL);

    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Images");
    gtk_file_filter_add_pattern(filter, "*.png");
    gtk_file_filter_add_pattern(filter, "*.jpg");
    gtk_file_filter_add_pattern(filter, "*.jpeg");
    gtk_file_filter_add_pattern(filter, "*.bmp");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    (void)button;

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path) {
            load_image(context, path);
            g_free(path);
        }
    }
    gtk_widget_destroy(dialog);
}

static void on_select_toggled(GtkToggleButton *button, gpointer data)
{
    AppContext *context = data;
    context->selecting = gtk_toggle_button_get_active(button);
    if (context->image) {
        GdkWindow *window = gtk_widget_get_window(context->canvas);
        if (window) {
            GdkCursor *cursor = gdk_cursor_new_from_name(
                gdk_display_get_default(), context->selecting ? "crosshair" : "default");
            if (cursor) {
                gdk_window_set_cursor(window, cursor);
                g_object_unref(cursor);
            }
        }
    }
    if (context->selecting)
        set_status(context, "Drag on the image to select the zone to restore.");
    else
        set_status(context, "Zone selection off.");
}

static void on_clear_clicked(GtkButton *button, gpointer data)
{
    AppContext *context = data;
    (void)button;
    context->has_selection = 0;
    context->selecting = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(context->select_button), FALSE);
    gtk_widget_queue_draw(context->canvas);
    set_status(context, "Zone cleared. Processing uses the whole image.");
}

static void on_zoom_clicked(GtkButton *button, gpointer data)
{
    AppContext *context = data;
    const char *label = gtk_button_get_label(button);
    if (!label)
        return;
    if (strcmp(label, "Zoom +") == 0)
        context->zoom *= 1.2;
    else
        context->zoom /= 1.2;
    if (context->zoom < 0.2)
        context->zoom = 0.2;
    if (context->zoom > 8.0)
        context->zoom = 8.0;
    gtk_widget_queue_draw(context->canvas);
}

static void on_paned_mapped(GtkWidget *widget, gpointer data)
{
    AppContext *context = data;
    int width = gtk_widget_get_allocated_width(widget);
    if (width > 400)
        gtk_paned_set_position(GTK_PANED(widget), (int)((double)width * 0.55));
    (void)context;
}

static void on_window_destroy(GtkWidget *widget, gpointer data)
{
    AppContext *context = data;
    (void)widget;
    if (context->busy)
        return;
    zone_list_clear(&context->zones);
    release_results(context);
    if (context->base)
        g_object_unref(context->base);
    context->base = NULL;
    image_free(context->image);
    context->image = NULL;
    g_free(context);
}

static GtkWidget *build_toolbar(AppContext *context)
{
    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 8);

    context->open_button = gtk_button_new_with_label("Open image");
    g_signal_connect(context->open_button, "clicked", G_CALLBACK(on_open_clicked), context);
    gtk_box_pack_start(GTK_BOX(toolbar), context->open_button, FALSE, FALSE, 0);

    context->process_button = gtk_button_new_with_label("Process");
    g_signal_connect(context->process_button, "clicked", G_CALLBACK(on_process_clicked), context);
    gtk_box_pack_start(GTK_BOX(toolbar), context->process_button, FALSE, FALSE, 0);

    context->select_button = gtk_toggle_button_new_with_label("Select zone");
    g_signal_connect(context->select_button, "toggled", G_CALLBACK(on_select_toggled), context);
    gtk_box_pack_start(GTK_BOX(toolbar), context->select_button, FALSE, FALSE, 0);

    GtkWidget *clear_button = gtk_button_new_with_label("Clear zone");
    g_signal_connect(clear_button, "clicked", G_CALLBACK(on_clear_clicked), context);
    gtk_box_pack_start(GTK_BOX(toolbar), clear_button, FALSE, FALSE, 0);

    GtkWidget *zoom_out = gtk_button_new_with_label("Zoom -");
    g_signal_connect(zoom_out, "clicked", G_CALLBACK(on_zoom_clicked), context);
    gtk_box_pack_start(GTK_BOX(toolbar), zoom_out, FALSE, FALSE, 0);

    GtkWidget *zoom_in = gtk_button_new_with_label("Zoom +");
    g_signal_connect(zoom_in, "clicked", G_CALLBACK(on_zoom_clicked), context);
    gtk_box_pack_start(GTK_BOX(toolbar), zoom_in, FALSE, FALSE, 0);

    return toolbar;
}

static GtkWidget *build_left_panel(AppContext *context)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title), "<b>Selected image</b>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(panel), title, FALSE, FALSE, 0);

    context->canvas = gtk_drawing_area_new();
    gtk_widget_set_hexpand(context->canvas, TRUE);
    gtk_widget_set_vexpand(context->canvas, TRUE);
    gtk_widget_add_events(context->canvas,
                          GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(context->canvas, "draw", G_CALLBACK(on_canvas_draw), context);
    g_signal_connect(context->canvas, "button-press-event", G_CALLBACK(on_canvas_press), context);
    g_signal_connect(context->canvas, "motion-notify-event", G_CALLBACK(on_canvas_motion), context);
    g_signal_connect(context->canvas, "button-release-event", G_CALLBACK(on_canvas_release), context);
    gtk_box_pack_start(GTK_BOX(panel), context->canvas, TRUE, TRUE, 0);

    GtkWidget *caption = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(caption), "<b>Detected blurred zones</b>");
    gtk_widget_set_halign(caption, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(panel), caption, FALSE, FALSE, 0);

    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_widget_set_size_request(scroller, -1, 120);
    context->zone_strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_add(GTK_CONTAINER(scroller), context->zone_strip);
    gtk_box_pack_start(GTK_BOX(panel), scroller, FALSE, FALSE, 0);

    return panel;
}

static GtkWidget *build_right_panel(AppContext *context)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title), "<b>Restored images</b>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(panel), title, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    gtk_widget_set_hexpand(grid, TRUE);
    gtk_widget_set_vexpand(grid, TRUE);

    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++) {
        GtkWidget *frame = gtk_frame_new(NULL);
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_container_set_border_width(GTK_CONTAINER(box), 4);

        GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkWidget *label = gtk_label_new(algorithm_name((Algorithm)algorithm));
        gtk_widget_set_halign(label, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(header), label, TRUE, TRUE, 0);

        GtkWidget *settings_button = gtk_button_new_with_label("Settings");
        g_object_set_data(G_OBJECT(settings_button), "algorithm", GINT_TO_POINTER(algorithm));
        g_signal_connect(settings_button, "clicked", G_CALLBACK(on_settings_clicked), context);
        gtk_box_pack_end(GTK_BOX(header), settings_button, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), header, FALSE, FALSE, 0);

        GtkWidget *area = gtk_drawing_area_new();
        gtk_widget_set_size_request(area, 220, 160);
        gtk_widget_set_hexpand(area, TRUE);
        gtk_widget_set_vexpand(area, TRUE);
        gtk_widget_set_tooltip_text(area, "Click to open the image full screen");
        gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK);
        g_object_set_data(G_OBJECT(area), "algorithm", GINT_TO_POINTER(algorithm));
        g_signal_connect(area, "draw", G_CALLBACK(on_result_draw), context);
        g_signal_connect(area, "button-press-event", G_CALLBACK(on_result_pressed), context);
        gtk_box_pack_start(GTK_BOX(box), area, TRUE, TRUE, 0);

        gtk_container_add(GTK_CONTAINER(frame), box);
        gtk_grid_attach(GTK_GRID(grid), frame, algorithm % 2, algorithm / 2, 1, 1);
        context->result_areas[algorithm] = area;
    }

    for (int column = 0; column < 2; column++)
        gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);

    gtk_box_pack_start(GTK_BOX(panel), grid, TRUE, TRUE, 0);
    return panel;
}

static void activate(GtkApplication *application, gpointer data)
{
    (void)data;
    AppContext *context = g_new0(AppContext, 1);
    context->zoom = 1.0;
    for (int algorithm = 0; algorithm < ALGORITHM_COUNT; algorithm++)
        deblur_default_params((Algorithm)algorithm, &context->params[algorithm]);

    GtkWidget *window = gtk_application_window_new(application);
    context->window = window;
    gtk_window_set_title(GTK_WINDOW(window), "Reverse Blurring");
    gtk_window_set_default_size(GTK_WINDOW(window), 1320, 860);
    gtk_container_set_border_width(GTK_CONTAINER(window), 6);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_add(GTK_CONTAINER(window), root);

    gtk_box_pack_start(GTK_BOX(root), build_toolbar(context), FALSE, FALSE, 0);

    context->paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_pack1(GTK_PANED(context->paned), build_left_panel(context), TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(context->paned), build_right_panel(context), TRUE, FALSE);
    g_signal_connect(context->paned, "map", G_CALLBACK(on_paned_mapped), context);
    gtk_box_pack_start(GTK_BOX(root), context->paned, TRUE, TRUE, 0);

    context->status_label = gtk_label_new("Open an image to start.");
    gtk_widget_set_halign(context->status_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(root), context->status_label, FALSE, FALSE, 0);

    g_object_set_data(G_OBJECT(window), "context", context);
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), context);
    gtk_widget_show_all(window);
}

int gui_run(int argc, char **argv)
{
    if (!gtk_init_check(&argc, &argv)) {
        g_printerr("Cannot open a display. Start WSLg or an X server, or set DISPLAY.\n");
        return 1;
    }

    GtkApplication *application = gtk_application_new("fr.epita.reverse_blurring",
                                                     (GApplicationFlags)0);
    g_signal_connect(application, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return status;
}
