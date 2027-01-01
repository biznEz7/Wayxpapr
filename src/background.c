/* The built-in Wayland renderer: one layer-shell surface behind everything on each
 * display. Wayland shows a surface only while its program lives, so this runs until
 * the session ends or another wallpaper takes over. */
#define _GNU_SOURCE /* memfd_create */

#include "wayxpapr.h"
#include "layer-shell.h"

#include <malloc.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct {
    const Config *config;
    struct wl_display *display;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wp_viewporter *viewporter; /* may be NULL */
    GPtrArray *outputs;               /* of Output */
    gboolean out_of_memory;

    /* The last image used, so that displays sharing one load it once. */
    char *image_path;
    GdkPixbuf *image; /* NULL if it can't be read */
} Renderer;

typedef struct {
    Renderer *renderer;
    uint32_t id; /* the registry's number for it */
    struct wl_output *output;
    char *name; /* the connector, such as DP-1; NULL if the compositor doesn't say */
    int mode_width, mode_height; /* real pixels, before rotation */
    int transform, scale;

    struct wl_surface *surface; /* NULL when no wallpaper is shown here */
    struct zwlr_layer_surface_v1 *layer;
    struct wp_viewport *viewport;
    int width, height; /* in the compositor's units; 0 until configured */
    int drawn_width, drawn_height; /* pixels in the picture on show */
} Output;

/* ---- Drawing ---- */

static void forget_image(Renderer *renderer)
{
    g_clear_object(&renderer->image);
    g_clear_pointer(&renderer->image_path, g_free);
}

static GdkPixbuf *find_image(Renderer *renderer, const Wallpaper *wallpaper)
{
    if (wallpaper->mode == MODE_SOLID)
        return NULL;
    if (g_strcmp0(renderer->image_path, wallpaper->file) != 0) {
        g_autoptr(GError) problem = NULL;
        g_autofree char *path = expand_path(wallpaper->file);
        forget_image(renderer);
        renderer->image_path = g_strdup(wallpaper->file);
        renderer->image = load_image(path, 0, &problem);
        if (!renderer->image)
            g_printerr("wayxpapr: %s; using the background color\n",
                       problem ? problem->message : "can't load the image");
    }
    return renderer->image;
}

static void on_buffer_release(void *data, struct wl_buffer *buffer)
{
    (void)data;
    wl_buffer_destroy(buffer); /* the compositor has its own copy now */
}

static const struct wl_buffer_listener buffer_listener = {.release = on_buffer_release};

static struct wl_buffer *draw_buffer(Renderer *renderer, const Wallpaper *wallpaper, int width,
                                     int height)
{
    g_autoptr(GdkPixbuf) canvas = compose(find_image(renderer, wallpaper), wallpaper->mode,
                                          wallpaper->color, width, height, 1.0);
    if (!canvas)
        return NULL;
    size_t size = (size_t)width * height * 4;
    int fd = memfd_create("wayxpapr", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)size) < 0) {
        if (fd >= 0)
            close(fd);
        return NULL;
    }
    struct wl_buffer *buffer = NULL;
    guint8 *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels != MAP_FAILED) {
        canvas_to_bgrx(canvas, pixels);
        munmap(pixels, size);
        struct wl_shm_pool *pool = wl_shm_create_pool(renderer->shm, fd, (int32_t)size);
        buffer = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4,
                                           WL_SHM_FORMAT_XRGB8888);
        wl_shm_pool_destroy(pool);
        wl_buffer_add_listener(buffer, &buffer_listener, NULL);
    }
    close(fd);
    return buffer;
}

/* Bring one display up to date, drawing only if its size in pixels has changed. */
static void draw_output(Output *output)
{
    Renderer *renderer = output->renderer;
    const Wallpaper *wallpaper = config_find(renderer->config, output->name ? output->name : "");
    if (!wallpaper || output->width <= 0 || output->height <= 0)
        return;

    /* With a viewport the picture can have exactly the display's own pixels, which
     * stays sharp at fractional scales. Otherwise use the whole-number scale. */
    int width = output->width * output->scale, height = output->height * output->scale;
    if (output->viewport && output->mode_width > 0 && output->mode_height > 0) {
        gboolean sideways = output->transform & 1;
        width = sideways ? output->mode_height : output->mode_width;
        height = sideways ? output->mode_width : output->mode_height;
    }

    if (width != output->drawn_width || height != output->drawn_height) {
        struct wl_buffer *buffer = draw_buffer(renderer, wallpaper, width, height);
        if (!buffer) {
            renderer->out_of_memory = TRUE;
            return;
        }
        wl_surface_attach(output->surface, buffer, 0, 0);
        wl_surface_damage_buffer(output->surface, 0, 0, width, height);
        output->drawn_width = width;
        output->drawn_height = height;
    }
    if (output->viewport)
        viewport_set_destination(output->viewport, output->width, output->height);
    else
        wl_surface_set_buffer_scale(output->surface, output->scale);
    wl_surface_commit(output->surface);
}

/* ---- Surfaces ---- */

static void hide_output(Output *output)
{
    if (output->viewport)
        viewport_destroy(output->viewport);
    if (output->layer)
        layer_surface_destroy(output->layer);
    if (output->surface)
        wl_surface_destroy(output->surface);
    output->viewport = NULL;
    output->layer = NULL;
    output->surface = NULL;
    output->width = output->height = 0;
    output->drawn_width = output->drawn_height = 0;
}

static void on_configure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial,
                         uint32_t width, uint32_t height)
{
    Output *output = data;
    output->width = (int)width;
    output->height = (int)height;
    layer_surface_ack_configure(layer, serial);
    draw_output(output);
}

static void on_closed(void *data, struct zwlr_layer_surface_v1 *layer)
{
    (void)layer;
    hide_output(data);
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = on_configure,
    .closed = on_closed,
};

static void show_output(Output *output)
{
    Renderer *renderer = output->renderer;
    if (!config_find(renderer->config, output->name ? output->name : ""))
        return;
    output->surface = wl_compositor_create_surface(renderer->compositor);

    /* Let clicks on the desktop through to the compositor, for its root menu. */
    struct wl_region *nowhere = wl_compositor_create_region(renderer->compositor);
    wl_surface_set_input_region(output->surface, nowhere);
    wl_region_destroy(nowhere);

    if (renderer->viewporter)
        output->viewport = viewporter_get_viewport(renderer->viewporter, output->surface);
    output->layer = layer_shell_get_surface(renderer->layer_shell, output->surface,
                                            output->output, LAYER_BACKGROUND, "wallpaper");
    layer_surface_add_listener(output->layer, &layer_listener, output);
    layer_surface_set_anchor(output->layer, ANCHOR_ALL_EDGES);
    layer_surface_set_exclusive_zone(output->layer, -1); /* go under the panels too */
    wl_surface_commit(output->surface); /* the answer is a configure event */
}

/* ---- Displays ---- */

static void on_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
                        int32_t physical_width, int32_t physical_height, int32_t subpixel,
                        const char *make, const char *model, int32_t transform)
{
    (void)wl_output, (void)x, (void)y, (void)physical_width, (void)physical_height;
    (void)subpixel, (void)make, (void)model;
    ((Output *)data)->transform = transform;
}

static void on_mode(void *data, struct wl_output *wl_output, uint32_t flags, int32_t width,
                    int32_t height, int32_t refresh)
{
    (void)wl_output, (void)refresh;
    Output *output = data;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        output->mode_width = width;
        output->mode_height = height;
    }
}

static void on_scale(void *data, struct wl_output *wl_output, int32_t scale)
{
    (void)wl_output;
    ((Output *)data)->scale = scale;
}

static void on_name(void *data, struct wl_output *wl_output, const char *name)
{
    (void)wl_output;
    Output *output = data;
    g_free(output->name);
    output->name = g_strdup(name);
}

static void on_description(void *data, struct wl_output *wl_output, const char *description)
{
    (void)data, (void)wl_output, (void)description;
}

/* Everything about a display has arrived, or a change to it has. */
static void on_done(void *data, struct wl_output *wl_output)
{
    (void)wl_output;
    Output *output = data;
    if (output->surface)
        draw_output(output);
    else
        show_output(output);
}

static const struct wl_output_listener output_listener = {
    .geometry = on_geometry,
    .mode = on_mode,
    .done = on_done,
    .scale = on_scale,
    .name = on_name,
    .description = on_description,
};

static void output_free(gpointer data)
{
    Output *output = data;
    hide_output(output);
    if (wl_output_get_version(output->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
        wl_output_release(output->output);
    else
        wl_output_destroy(output->output);
    g_free(output->name);
    g_free(output);
}

static void on_global(void *data, struct wl_registry *registry, uint32_t id,
                      const char *interface, uint32_t version)
{
    Renderer *renderer = data;
    if (g_str_equal(interface, wl_compositor_interface.name) && version >= 4) {
        renderer->compositor = wl_registry_bind(registry, id, &wl_compositor_interface, 4);
    } else if (g_str_equal(interface, wl_shm_interface.name)) {
        renderer->shm = wl_registry_bind(registry, id, &wl_shm_interface, 1);
    } else if (g_str_equal(interface, zwlr_layer_shell_v1_interface.name)) {
        renderer->layer_shell =
            wl_registry_bind(registry, id, &zwlr_layer_shell_v1_interface, 1);
    } else if (g_str_equal(interface, wp_viewporter_interface.name)) {
        renderer->viewporter = wl_registry_bind(registry, id, &wp_viewporter_interface, 1);
    } else if (g_str_equal(interface, wl_output_interface.name) && version >= 2) {
        Output *output = g_new0(Output, 1);
        output->renderer = renderer;
        output->id = id;
        output->scale = 1;
        output->output =
            wl_registry_bind(registry, id, &wl_output_interface, MIN(version, 4));
        wl_output_add_listener(output->output, &output_listener, output);
        g_ptr_array_add(renderer->outputs, output);
    }
}

static void on_global_remove(void *data, struct wl_registry *registry, uint32_t id)
{
    (void)registry;
    Renderer *renderer = data;
    for (guint i = 0; i < renderer->outputs->len; i++) {
        if (((Output *)g_ptr_array_index(renderer->outputs, i))->id == id) {
            g_ptr_array_remove_index(renderer->outputs, i);
            return;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = on_global,
    .global_remove = on_global_remove,
};

/* ---- Running ---- */

static gboolean all_drawn(const Renderer *renderer)
{
    for (guint i = 0; i < renderer->outputs->len; i++) {
        const Output *output = g_ptr_array_index(renderer->outputs, i);
        if (output->surface && output->drawn_width == 0)
            return FALSE;
    }
    return TRUE;
}

/* Connect and put the wallpaper up everywhere. */
static gboolean start(Renderer *renderer, GError **error)
{
    renderer->display = wl_display_connect(NULL);
    if (!renderer->display) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "can't connect to the Wayland compositor");
        return FALSE;
    }
    struct wl_registry *registry = wl_display_get_registry(renderer->display);
    wl_registry_add_listener(registry, &registry_listener, renderer);
    gboolean connected = wl_display_roundtrip(renderer->display) >= 0;
    if (connected && !renderer->layer_shell) {
        g_set_error(error, WAYXPAPR_ERROR, 0,
                    "this compositor has no layer-shell support, which wallpapers need");
        return FALSE;
    }
    if (connected && (!renderer->compositor || !renderer->shm)) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "this compositor is too old");
        return FALSE;
    }

    /* One trip for the displays' details, one for the surfaces, and more if needed.
     * A display that is switched off may not answer, so don't wait for ever. */
    connected = connected && wl_display_roundtrip(renderer->display) >= 0;
    for (int i = 0; connected && i < 100; i++) {
        connected = wl_display_roundtrip(renderer->display) >= 0;
        if (all_drawn(renderer) || renderer->out_of_memory)
            break;
        g_usleep(10 * 1000);
    }
    connected = connected && wl_display_roundtrip(renderer->display) >= 0;
    if (!connected) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "the compositor rejected the wallpaper (%s)",
                    g_strerror(wl_display_get_error(renderer->display)));
        return FALSE;
    }
    if (renderer->out_of_memory) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "not enough memory for the wallpaper");
        return FALSE;
    }
    return TRUE;
}

gboolean run_background(const Config *config, void (*ready)(gpointer), gpointer data,
                        GError **error)
{
    Renderer renderer = {.config = config, .outputs = g_ptr_array_new_with_free_func(output_free)};
    if (!start(&renderer, error))
        return FALSE; /* the caller exits, which cleans up */
    ready(data);

    do {
        /* Waiting may take days: hand the memory for the image back first. */
        forget_image(&renderer);
        malloc_trim(0);
    } while (wl_display_dispatch(renderer.display) >= 0);
    return TRUE; /* the compositor has gone */
}
