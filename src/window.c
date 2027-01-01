/* The window. Built once against GTK 3 and once against GTK 4, as plug-ins; the
 * differences are kept together in the first section. */
#include "wayxpapr.h"

#include <glib/gstdio.h>
#include <gmodule.h>
#include <gtk/gtk.h>
#include <string.h>

#define GTK4 GTK_CHECK_VERSION(4, 0, 0)
#define NEW_DIALOGS GTK_CHECK_VERSION(4, 10, 0) /* GtkFileDialog, GtkColorDialogButton */

enum { THUMB_W = 160, THUMB_H = 100, PREVIEW_W = 560, PREVIEW_H = 240 };

/* GTK 4 shows pictures at any size, so draw them at 2x to stay sharp on HiDPI. */
enum { DETAIL = GTK4 ? 2 : 1 };

static const char *const mode_labels[N_MODES + 1] = {
    "Fill (crop to cover)", "Fit (keep whole image)", "Stretch",
    "Center (actual size)", "Tile",                   "Solid color only",
    NULL,
};

static const char *const image_extensions[] = {
    ".avif", ".bmp", ".gif", ".heic", ".jpeg", ".jpg",
    ".jxl",  ".png", ".svg", ".tif",  ".tiff", ".webp",
};

typedef struct {
    char *name;
    int width, height; /* in real pixels */
} Screen;

typedef struct {
    Config *config;
    const char *backend;
    GtkApplication *application;

    GtkWidget *window; /* NULL once closed */
    GtkWidget *location, *preview, *grid, *output, *mode, *color, *status, *apply;

    GPtrArray *screens; /* of Screen */
    GPtrArray *files;   /* of char *, in the same order as the grid */
    char *folder; /* NULL until one is chosen with Browse */
    char *selected;   /* "" when nothing is */
    gboolean changed; /* the user has picked something not yet applied */
    gboolean loading; /* code, not the user, is moving the controls */

    /* Bumped to make jobs already queued for the worker threads stale. */
    int generation, preview_job;
    GThreadPool *thumb_pool, *preview_pool;

    /* Used only by the preview thread. */
    char *cached_path;
    GdkPixbuf *cached_image;
} App;

/* ---- What differs between GTK versions ---- */

static void box_add(GtkWidget *box, GtkWidget *child)
{
#if GTK4
    gtk_box_append(GTK_BOX(box), child);
#else
    gtk_container_add(GTK_CONTAINER(box), child);
#endif
}

/* A fixed-size slot for a pixbuf. */
static GtkWidget *canvas_new(int width, int height)
{
#if GTK4
    /* A picture asks for its full pixel size. As an overlay it isn't measured, so
     * the empty box underneath decides the size instead. */
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *room = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(room, width, height);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), room);
    GtkWidget *picture = gtk_picture_new();
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), picture);
    g_object_set_data(G_OBJECT(overlay), "picture", picture);
    return overlay;
#else
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_size_request(image, width, height);
    return image;
#endif
}

static void canvas_show(GtkWidget *canvas, GdkPixbuf *pixbuf)
{
#if GTK4
    g_autoptr(GBytes) pixels = gdk_pixbuf_read_pixel_bytes(pixbuf);
    GdkTexture *texture = gdk_memory_texture_new(
        gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf), GDK_MEMORY_R8G8B8, pixels,
        gdk_pixbuf_get_rowstride(pixbuf));
    gtk_picture_set_paintable(g_object_get_data(G_OBJECT(canvas), "picture"),
                              GDK_PAINTABLE(texture));
    g_object_unref(texture);
#else
    gtk_image_set_from_pixbuf(GTK_IMAGE(canvas), pixbuf);
#endif
}

static void canvas_show_missing(GtkWidget *canvas)
{
#if GTK4
    GtkWidget *icon = gtk_image_new_from_icon_name("image-missing");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 48);
    gtk_overlay_add_overlay(GTK_OVERLAY(canvas), icon);
#else
    gtk_image_set_from_icon_name(GTK_IMAGE(canvas), "image-missing", GTK_ICON_SIZE_DIALOG);
#endif
}

/* A pull-down button. */
static GtkWidget *choice_new(const char *const *labels, const char *tooltip,
                             void (*changed)(App *), App *app)
{
#if GTK4
    GtkWidget *choice = gtk_drop_down_new_from_strings(labels);
    g_signal_connect_swapped(choice, "notify::selected", G_CALLBACK(changed), app);
#else
    GtkWidget *choice = gtk_combo_box_text_new();
    for (; *labels; labels++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), *labels);
    gtk_combo_box_set_active(GTK_COMBO_BOX(choice), 0);
    g_signal_connect_swapped(choice, "changed", G_CALLBACK(changed), app);
#endif
    gtk_widget_set_tooltip_text(choice, tooltip);
    return choice;
}

static int choice_get(GtkWidget *choice)
{
#if GTK4
    return (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(choice));
#else
    return gtk_combo_box_get_active(GTK_COMBO_BOX(choice));
#endif
}

static void choice_set(GtkWidget *choice, int index)
{
#if GTK4
    gtk_drop_down_set_selected(GTK_DROP_DOWN(choice), (guint)index);
#else
    gtk_combo_box_set_active(GTK_COMBO_BOX(choice), index);
#endif
}

static GtkWidget *color_new(const char *tooltip, void (*changed)(App *), App *app)
{
#if NEW_DIALOGS
    GtkColorDialog *dialog = gtk_color_dialog_new();
    gtk_color_dialog_set_with_alpha(dialog, FALSE);
    GtkWidget *button = gtk_color_dialog_button_new(dialog);
    g_signal_connect_swapped(button, "notify::rgba", G_CALLBACK(changed), app);
#else
    GtkWidget *button = gtk_color_button_new();
    g_signal_connect_swapped(button, "color-set", G_CALLBACK(changed), app);
#endif
    gtk_widget_set_tooltip_text(button, tooltip);
    return button;
}

static guint32 color_get(GtkWidget *button)
{
    GdkRGBA rgba;
#if NEW_DIALOGS
    rgba = *gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(button));
#else
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(button), &rgba);
#endif
    return (guint32)(rgba.red * 255 + 0.5) << 16 | (guint32)(rgba.green * 255 + 0.5) << 8 |
           (guint32)(rgba.blue * 255 + 0.5);
}

static void color_set(GtkWidget *button, guint32 color)
{
    GdkRGBA rgba = {
        .red = (color >> 16 & 0xff) / 255.0,
        .green = (color >> 8 & 0xff) / 255.0,
        .blue = (color & 0xff) / 255.0,
        .alpha = 1,
    };
#if NEW_DIALOGS
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(button), &rgba);
#else
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(button), &rgba);
#endif
}

static void screen_free(gpointer data)
{
    Screen *screen = data;
    g_free(screen->name);
    g_free(screen);
}

/* Displays GTK can't name are left out: they can't be chosen one by one. */
static void add_screen(GPtrArray *screens, GdkMonitor *monitor, const char *name)
{
    if (!name)
        return;
    GdkRectangle area;
    gdk_monitor_get_geometry(monitor, &area);
    int scale = gdk_monitor_get_scale_factor(monitor);
    Screen *screen = g_new0(Screen, 1);
    screen->name = g_strdup(name);
    screen->width = area.width * scale;
    screen->height = area.height * scale;
    g_ptr_array_add(screens, screen);
}

static GPtrArray *find_screens(void)
{
    GPtrArray *screens = g_ptr_array_new_with_free_func(screen_free);
    GdkDisplay *display = gdk_display_get_default();
#if GTK4
    GListModel *monitors = gdk_display_get_monitors(display);
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        GdkMonitor *monitor = g_list_model_get_item(monitors, i);
        add_screen(screens, monitor, gdk_monitor_get_connector(monitor));
        g_object_unref(monitor);
    }
#else
    /* Deprecated, but GTK 3 has no other way to get a connector name. */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    for (int i = 0; i < gdk_display_get_n_monitors(display); i++) {
        g_autofree char *name =
            gdk_screen_get_monitor_plug_name(gdk_display_get_default_screen(display), i);
        add_screen(screens, gdk_display_get_monitor(display, i), name);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
#endif
    return screens;
}

/* ---- Small helpers ---- */

static void say(App *app, const char *text)
{
    gtk_label_set_text(GTK_LABEL(app->status), text);
    gtk_widget_set_tooltip_text(app->status, text);
}

static GtkWidget *label_new(PangoEllipsizeMode ellipsize)
{
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), ellipsize);
    gtk_widget_set_hexpand(label, TRUE);
    return label;
}

/* The entry chosen in the display pull-down, or NULL for all displays. */
static const Screen *chosen_screen(App *app)
{
    int index = choice_get(app->output);
    return index < 1 ? NULL : g_ptr_array_index(app->screens, index - 1);
}

static Wallpaper *current_wallpaper(App *app)
{
    const Screen *screen = chosen_screen(app);
    return wallpaper_new(screen ? screen->name : ALL_OUTPUTS, app->selected,
                         choice_get(app->mode), color_get(app->color));
}

/* ---- Preview ---- */

typedef struct {
    App *app;
    int id;
    Wallpaper *wallpaper;
    int width, height; /* of the display */
    GdkPixbuf *picture;
    char *problem;
} PreviewJob;

static void preview_job_free(gpointer data)
{
    PreviewJob *job = data;
    wallpaper_free(job->wallpaper);
    g_clear_object(&job->picture);
    g_free(job->problem);
    g_free(job);
}

static gboolean show_preview(gpointer data)
{
    PreviewJob *job = data;
    App *app = job->app;
    if (job->id == app->preview_job) {
        if (job->picture)
            canvas_show(app->preview, job->picture);
        if (job->problem)
            say(app, job->problem);
    }
    return G_SOURCE_REMOVE;
}

/* Runs in a worker thread. */
static void make_preview(gpointer data, gpointer user_data)
{
    PreviewJob *job = data;
    App *app = user_data;
    const Wallpaper *w = job->wallpaper;
    if (job->id != g_atomic_int_get(&app->preview_job)) {
        preview_job_free(job);
        return;
    }

    GdkPixbuf *image = NULL;
    if (*w->file && w->mode != MODE_SOLID) {
        if (g_strcmp0(app->cached_path, w->file) != 0) {
            g_autoptr(GError) error = NULL;
            g_clear_object(&app->cached_image);
            g_clear_pointer(&app->cached_path, g_free);
            app->cached_image = load_image(w->file, 0, &error);
            if (app->cached_image)
                app->cached_path = g_strdup(w->file);
            else
                job->problem = g_strdup(error ? error->message : "Can't load the image");
        }
        image = app->cached_image;
    }
    double zoom =
        MIN(PREVIEW_W / (double)job->width, PREVIEW_H / (double)job->height) * DETAIL;
    job->picture = compose(image, w->mode, w->color, MAX(1, (int)(job->width * zoom + 0.5)),
                           MAX(1, (int)(job->height * zoom + 0.5)), zoom);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, show_preview, job, preview_job_free);
}

static const char *folder_hint(App *app)
{
    if (!app->folder)
        return "Use Browse to choose your wallpaper folder";
    return app->files->len == 0 ? "No images in this folder" : "";
}

/* Bring the preview, the status line and the Apply button up to date. */
static void refresh(App *app)
{
    PreviewJob *job = g_new0(PreviewJob, 1);
    job->app = app;
    job->wallpaper = current_wallpaper(app);
    job->width = 1920;
    job->height = 1080;
    const Screen *screen = chosen_screen(app);
    if (!screen && app->screens->len > 0)
        screen = g_ptr_array_index(app->screens, 0);
    if (screen) {
        job->width = screen->width;
        job->height = screen->height;
    }

    gboolean ready = *app->selected || job->wallpaper->mode == MODE_SOLID;
    gtk_widget_set_sensitive(app->apply, ready);
    gtk_widget_set_tooltip_text(app->apply, ready ? NULL : "Select an image first");
    say(app, folder_hint(app));
    job->id = g_atomic_int_add(&app->preview_job, 1) + 1;
    g_thread_pool_push(app->preview_pool, job, NULL);
}

/* ---- The folder and its thumbnails ---- */

typedef struct {
    App *app;
    int generation;
    char *path;
    GtkWidget *canvas; /* alive for as long as the generation is current */
    GdkPixbuf *thumb;
} ThumbJob;

static void thumb_job_free(gpointer data)
{
    ThumbJob *job = data;
    g_free(job->path);
    g_clear_object(&job->thumb);
    g_free(job);
}

static gboolean show_thumb(gpointer data)
{
    ThumbJob *job = data;
    if (job->generation == job->app->generation) {
        if (job->thumb)
            canvas_show(job->canvas, job->thumb);
        else
            canvas_show_missing(job->canvas);
    }
    return G_SOURCE_REMOVE;
}

/* Runs in a worker thread. */
static void make_thumb(gpointer data, gpointer user_data)
{
    ThumbJob *job = data;
    App *app = user_data;
    if (job->generation != g_atomic_int_get(&app->generation)) {
        thumb_job_free(job);
        return;
    }
    g_autoptr(GdkPixbuf) image = load_image(job->path, 2 * THUMB_W, NULL);
    if (image)
        job->thumb = compose(image, MODE_FILL, 0, THUMB_W * DETAIL, THUMB_H * DETAIL, 1);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, show_thumb, job, thumb_job_free);
}

static gboolean has_image_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    for (gsize i = 0; dot && i < G_N_ELEMENTS(image_extensions); i++) {
        if (g_ascii_strcasecmp(dot, image_extensions[i]) == 0)
            return TRUE;
    }
    return FALSE;
}

static int compare_names(gconstpointer a, gconstpointer b)
{
    g_autofree char *name_a = g_filename_display_basename(*(char *const *)a);
    g_autofree char *name_b = g_filename_display_basename(*(char *const *)b);
    g_autofree char *key_a = g_utf8_casefold(name_a, -1);
    g_autofree char *key_b = g_utf8_casefold(name_b, -1);
    return strcmp(key_a, key_b);
}

static int find_file(App *app, const char *path)
{
    for (guint i = 0; i < app->files->len; i++) {
        if (g_str_equal(g_ptr_array_index(app->files, i), path))
            return (int)i;
    }
    return -1;
}

static void add_cell(App *app, const char *path)
{
    g_autofree char *name = g_filename_display_basename(path);
    GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *canvas = canvas_new(THUMB_W, THUMB_H);
    GtkWidget *caption = label_new(PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(caption), 0.5);
    gtk_label_set_max_width_chars(GTK_LABEL(caption), 16);
    gtk_label_set_text(GTK_LABEL(caption), name);
    gtk_widget_set_tooltip_text(cell, name);
    box_add(cell, canvas);
    box_add(cell, caption);
    gtk_flow_box_insert(GTK_FLOW_BOX(app->grid), cell, -1);

    ThumbJob *job = g_new0(ThumbJob, 1);
    job->app = app;
    job->generation = app->generation;
    job->path = g_strdup(path);
    job->canvas = canvas;
    g_thread_pool_push(app->thumb_pool, job, NULL);
}

static void open_folder(App *app, const char *folder)
{
    g_atomic_int_inc(&app->generation);
    app->loading = TRUE;
    GtkFlowBoxChild *child;
    while ((child = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(app->grid), 0))) {
#if GTK4
        gtk_flow_box_remove(GTK_FLOW_BOX(app->grid), GTK_WIDGET(child));
#else
        gtk_widget_destroy(GTK_WIDGET(child));
#endif
    }
    app->loading = FALSE;

    char *opened = g_strdup(folder); /* folder may be app->folder itself */
    g_free(app->folder);
    app->folder = opened;
    g_autofree char *shown = g_filename_display_name(opened);
    gtk_label_set_text(GTK_LABEL(app->location), shown);
    gtk_widget_set_tooltip_text(app->location, shown);

    g_ptr_array_set_size(app->files, 0);
    g_autoptr(GError) error = NULL;
    g_autoptr(GDir) directory = g_dir_open(opened, 0, &error);
    if (!directory)
        say(app, error->message);
    for (const char *name; directory && (name = g_dir_read_name(directory));) {
        g_autofree char *path = g_build_filename(opened, name, NULL);
        if (has_image_extension(name) && g_file_test(path, G_FILE_TEST_IS_REGULAR))
            g_ptr_array_add(app->files, g_steal_pointer(&path));
    }
    g_ptr_array_sort(app->files, compare_names);

    for (guint i = 0; i < app->files->len; i++)
        add_cell(app, g_ptr_array_index(app->files, i));
#if !GTK4
    gtk_widget_show_all(app->grid);
#endif
    if (directory)
        say(app, folder_hint(app));
}

/* Show an image, and select it if it is in the open folder. */
static void choose(App *app, const char *file)
{
    char *path = expand_path(file);
    g_free(app->selected);
    app->selected = path;
    int index = find_file(app, path);
    app->loading = TRUE;
    if (index >= 0)
        gtk_flow_box_select_child(
            GTK_FLOW_BOX(app->grid),
            gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(app->grid), index));
    else
        gtk_flow_box_unselect_all(GTK_FLOW_BOX(app->grid));
    app->loading = FALSE;
    refresh(app);
}

/* Load the saved wallpaper for the chosen display into the controls. */
static void show_saved(App *app)
{
    const Screen *screen = chosen_screen(app);
    const Wallpaper *saved = config_find(app->config, screen ? screen->name : ALL_OUTPUTS);
    if (!saved && app->config->outputs->len > 0) /* they were set one by one */
        saved = g_ptr_array_index(app->config->outputs, 0);
    if (saved) {
        app->loading = TRUE;
        choice_set(app->mode, saved->mode);
        color_set(app->color, saved->color);
        app->loading = FALSE;
        g_autofree char *path = expand_path(saved->file);
        if (*saved->file && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            choose(app, path);
            return;
        }
    }
    refresh(app);
}

/* ---- What the user does ---- */

static void on_select(App *app)
{
    if (app->loading)
        return;
    GList *children = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(app->grid));
    if (children) {
        int index = gtk_flow_box_child_get_index(children->data);
        g_free(app->selected);
        app->selected = g_strdup(g_ptr_array_index(app->files, index));
        app->changed = TRUE;
        refresh(app);
    }
    g_list_free(children);
}

static void on_output(App *app)
{
    /* Don't throw away a picture chosen before the display was. */
    if (app->changed)
        refresh(app);
    else if (!app->loading)
        show_saved(app);
}

static void on_option(App *app)
{
    if (!app->loading) {
        app->changed = TRUE;
        refresh(app);
    }
}

static void choose_folder(App *app, GFile *folder)
{
    g_autofree char *path = g_file_get_path(folder);
    if (!path) {
        say(app, "That folder isn't on this computer");
        return;
    }
    open_folder(app, path);

    /* Remember it for next time, even if nothing is applied. */
    g_autoptr(GError) error = NULL;
    g_free(app->config->folder);
    app->config->folder = g_strdup(path);
    if (!config_save(app->config, app->config->path, &error)) {
        g_autofree char *message =
            g_strdup_printf("Can't remember this folder: %s", error->message);
        say(app, message);
    }
}

#if NEW_DIALOGS
static void on_folder_chosen(GObject *dialog, GAsyncResult *result, gpointer data)
{
    App *app = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) folder =
        gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(dialog), result, &error);
    if (!app->window)
        return;
    if (folder)
        choose_folder(app, folder);
    else if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
             !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED))
        say(app, error->message);
}
#else
static void on_folder_response(GtkNativeDialog *dialog, int response, gpointer data)
{
    App *app = data;
    if (response == GTK_RESPONSE_ACCEPT && app->window) {
        g_autoptr(GFile) folder = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
        if (folder)
            choose_folder(app, folder);
    }
    g_object_unref(dialog);
}
#endif

static void on_browse(App *app)
{
    const char *title = "Choose a Wallpaper Folder";
    g_autoptr(GFile) start =
        g_file_new_for_path(app->folder ? app->folder : g_get_home_dir());
#if NEW_DIALOGS
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, title);
    gtk_file_dialog_set_initial_folder(dialog, start);
    gtk_file_dialog_select_folder(dialog, GTK_WINDOW(app->window), NULL, on_folder_chosen, app);
    g_object_unref(dialog);
#else
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(
        title, GTK_WINDOW(app->window), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, NULL,
        NULL);
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(dialog), TRUE);
#if GTK4
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), start, NULL);
#else
    gtk_file_chooser_set_current_folder_file(GTK_FILE_CHOOSER(dialog), start, NULL);
#endif
    g_signal_connect(dialog, "response", G_CALLBACK(on_folder_response), app);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
#endif
}

/* ---- Apply ---- */

typedef struct {
    App *app;
    Config *updated;
    char *trial; /* a temporary config file */
} ApplyJob;

static void apply_done(ApplyJob *job, char *message, gboolean applied)
{
    App *app = job->app;
    if (!applied)
        app->changed = TRUE;
    if (app->window) {
        gtk_widget_set_sensitive(app->apply, TRUE);
        say(app, message);
    }
    if (job->trial) {
        g_autofree char *folder = g_path_get_dirname(job->trial);
        g_remove(job->trial);
        g_rmdir(folder);
    }
    g_free(message);
    g_free(job->trial);
    config_free(job->updated);
    g_free(job);
    g_application_release(G_APPLICATION(app->application));
}

static void on_restore_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    GSubprocess *process = G_SUBPROCESS(source);
    ApplyJob *job = data;
    App *app = job->app;
    g_autoptr(GError) error = NULL;
    g_autofree char *notes = NULL;

    if (!g_subprocess_communicate_utf8_finish(process, result, NULL, &notes, &error)) {
        apply_done(job, g_strdup_printf("Not applied: %s", error->message), FALSE);
        return;
    }
    g_strchomp(notes);
    const char *note = strrchr(notes, '\n');
    note = note ? note + 1 : notes;
    if (g_str_has_prefix(note, "wayxpapr: "))
        note += strlen("wayxpapr: ");

    if (!g_subprocess_get_successful(process)) {
        apply_done(job, g_strdup_printf("Not applied: %s", note), FALSE);
        return;
    }
    /* Another folder may have been chosen in the meantime. */
    g_free(job->updated->folder);
    job->updated->folder = g_strdup(app->config->folder);
    config_free(app->config);
    app->config = g_steal_pointer(&job->updated);
    if (!config_save(app->config, app->config->path, &error))
        apply_done(job,
                   g_strdup_printf("Applied, but not saved for --restore: %s", error->message),
                   TRUE);
    else
        apply_done(job, *note ? g_strdup_printf("Applied; %s", note) : g_strdup("Applied"),
                   TRUE);
}

static void on_apply(App *app)
{
    if (!gtk_widget_get_sensitive(app->apply))
        return;
    gtk_widget_set_sensitive(app->apply, FALSE);
    say(app, "Applying…");
    app->changed = FALSE;
    g_application_hold(G_APPLICATION(app->application)); /* finish even if closed */

    ApplyJob *job = g_new0(ApplyJob, 1);
    job->app = app;
    job->updated = config_copy(app->config);
    config_assign(job->updated, current_wallpaper(app));

    /* Go through --restore itself, so what you see now is what you get at login. */
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) process = NULL;
    g_autofree char *folder = g_dir_make_tmp("wayxpapr-XXXXXX", &error);
    g_autofree char *program = g_file_read_link("/proc/self/exe", error ? NULL : &error);
    if (folder && program) {
        job->trial = g_build_filename(folder, "config.ini", NULL);
        if (config_save(job->updated, job->trial, &error)) {
            const char *command[] = {
                program, "--restore", "--config", job->trial, NULL, NULL, NULL,
            };
            if (app->backend) {
                command[4] = "--backend";
                command[5] = app->backend;
            }
            process = g_subprocess_newv(command, G_SUBPROCESS_FLAGS_STDERR_PIPE, &error);
        }
    }
    if (process)
        g_subprocess_communicate_utf8_async(process, NULL, NULL, on_restore_finished, job);
    else
        apply_done(job, g_strdup_printf("Not applied: %s", error->message), FALSE);
}

/* ---- Building the window ---- */

static void on_destroy(App *app)
{
    app->window = NULL;
    g_atomic_int_inc(&app->generation);
    g_atomic_int_inc(&app->preview_job);
}

static GtkWidget *build_top(App *app)
{
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *browse = gtk_button_new_with_mnemonic("_Browse…");
    gtk_widget_set_tooltip_text(browse,
                                "Choose the folder your wallpapers are in");
    g_signal_connect_swapped(browse, "clicked", G_CALLBACK(on_browse), app);
    box_add(top, browse);
    app->location = label_new(PANGO_ELLIPSIZE_MIDDLE);
    box_add(top, app->location);
    return top;
}

static GtkWidget *build_grid(App *app)
{
    app->grid = gtk_flow_box_new();
    GtkFlowBox *grid = GTK_FLOW_BOX(app->grid);
    gtk_widget_set_valign(app->grid, GTK_ALIGN_START);
    gtk_flow_box_set_homogeneous(grid, TRUE);
    gtk_flow_box_set_max_children_per_line(grid, 20);
    gtk_flow_box_set_activate_on_single_click(grid, FALSE);
    g_signal_connect_swapped(grid, "selected-children-changed", G_CALLBACK(on_select), app);
    g_signal_connect_swapped(grid, "child-activated", G_CALLBACK(on_apply), app);

#if GTK4
    GtkWidget *scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), app->grid);
#else
    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroller), app->grid);
#endif
    gtk_widget_set_vexpand(scroller, TRUE);
    return scroller;
}

static GtkWidget *build_bottom(App *app)
{
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    g_autoptr(GPtrArray) names = g_ptr_array_new();
    g_ptr_array_add(names, (char *)"All displays");
    for (guint i = 0; i < app->screens->len; i++)
        g_ptr_array_add(names, ((Screen *)g_ptr_array_index(app->screens, i))->name);
    g_ptr_array_add(names, NULL);
    app->output = choice_new((const char *const *)names->pdata, "Which display to change",
                             on_output, app);
    box_add(bottom, app->output);

    app->mode = choice_new(mode_labels, "How to place the image", on_option, app);
    box_add(bottom, app->mode);
    GtkWidget *color_label = gtk_label_new_with_mnemonic("Pick a back_ground color:");
    box_add(bottom, color_label);
    app->color = color_new("Shown wherever the image doesn't cover the screen", on_option, app);
    gtk_label_set_mnemonic_widget(GTK_LABEL(color_label), app->color);
    box_add(bottom, app->color);
    app->status = label_new(PANGO_ELLIPSIZE_END);
    box_add(bottom, app->status);

    app->apply = gtk_button_new_with_mnemonic("_Apply");
#if GTK4
    gtk_widget_add_css_class(app->apply, "suggested-action");
#else
    gtk_style_context_add_class(gtk_widget_get_style_context(app->apply), "suggested-action");
#endif
    g_signal_connect_swapped(app->apply, "clicked", G_CALLBACK(on_apply), app);
    box_add(bottom, app->apply);
    return bottom;
}

static void on_activate(GtkApplication *application, gpointer data)
{
    App *app = data;
    if (app->window) {
        gtk_window_present(GTK_WINDOW(app->window));
        return;
    }
    app->screens = find_screens();

    app->window = gtk_application_window_new(application);
    gtk_window_set_title(GTK_WINDOW(app->window), "Wayxpapr");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 900, 680);
    g_signal_connect_swapped(app->window, "destroy", G_CALLBACK(on_destroy), app);

    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    g_object_set(page, "margin-top", 12, "margin-bottom", 12, "margin-start", 12, "margin-end",
                 12, NULL);
    app->preview = canvas_new(-1, PREVIEW_H);
    box_add(page, build_top(app));
    box_add(page, app->preview);
    box_add(page, build_grid(app));
    box_add(page, build_bottom(app));
#if GTK4
    gtk_window_set_child(GTK_WINDOW(app->window), page);
#else
    gtk_container_add(GTK_CONTAINER(app->window), page);
    gtk_widget_show_all(page);
#endif
    gtk_widget_set_visible(app->output, app->screens->len > 1);

    /* Only ever open the folder the user chose. */
    g_autofree char *folder = expand_path(app->config->folder);
    if (*app->config->folder && g_file_test(folder, G_FILE_TEST_IS_DIR))
        open_folder(app, folder);
    show_saved(app);
    gtk_widget_grab_focus(app->grid);
    gtk_window_present(GTK_WINDOW(app->window));
}

G_MODULE_EXPORT int run_window(Config *config, const char *backend)
{
    App app = {
        .config = config,
        .backend = backend,
        .selected = g_strdup(""),
        .files = g_ptr_array_new_with_free_func(g_free),
    };
    int workers = (int)CLAMP(g_get_num_processors(), 1, 4);
    app.thumb_pool =
        g_thread_pool_new_full(make_thumb, &app, thumb_job_free, workers, FALSE, NULL);
    app.preview_pool =
        g_thread_pool_new_full(make_preview, &app, preview_job_free, 1, FALSE, NULL);

    /* GTK 3 names windows after the program. Docks look for a desktop file with the
     * same name, so use the one ours has. */
    g_set_prgname(APP_ID);
    app.application = gtk_application_new(APP_ID, 0);
    g_signal_connect(app.application, "activate", G_CALLBACK(on_activate), &app);
    int status = g_application_run(G_APPLICATION(app.application), 0, NULL);

    g_thread_pool_free(app.thumb_pool, TRUE, TRUE);
    g_thread_pool_free(app.preview_pool, TRUE, TRUE);
    g_object_unref(app.application);
    g_clear_pointer(&app.screens, g_ptr_array_unref);
    g_ptr_array_unref(app.files);
    g_clear_object(&app.cached_image);
    g_free(app.cached_path);
    g_free(app.folder);
    g_free(app.selected);
    config_free(app.config);
    return status;
}
