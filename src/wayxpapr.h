/* Wayxpapr - a wallpaper setter for X11 and Wayland, in the spirit of nitrogen. */
#pragma once

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>

#define WAYXPAPR_VERSION "0.4.0"
#define APP_ID "io.github.wayxpapr"
#define ALL_OUTPUTS "*" /* the output name that means "every display" */

/* For problems worth showing to the user as they are. */
#define WAYXPAPR_ERROR (g_quark_from_static_string("wayxpapr"))

/* ---- config.c ---- */

typedef enum {
    MODE_FILL,
    MODE_FIT,
    MODE_STRETCH,
    MODE_CENTER,
    MODE_TILE,
    MODE_SOLID,
    N_MODES
} Mode;

extern const char *const mode_ids[N_MODES + 1];

/* "wayland" is the built-in renderer and "swaybg" is that program. */
extern const char *const backend_ids[];

typedef struct {
    char *output; /* a connector name such as DP-1, or ALL_OUTPUTS */
    char *file;   /* never NULL; may start with ~ */
    Mode mode;
    guint32 color; /* 0xRRGGBB */
} Wallpaper;

typedef struct {
    char *path;
    char *folder;
    char *backend;      /* one of backend_ids */
    GPtrArray *outputs; /* of Wallpaper, one per output name */
} Config;

Wallpaper *wallpaper_new(const char *output, const char *file, Mode mode, guint32 color);
void wallpaper_free(Wallpaper *wallpaper);

Config *config_load(const char *path, GError **error);
Config *config_copy(const Config *config);
void config_free(Config *config);
gboolean config_save(const Config *config, const char *path, GError **error);
/* Use a wallpaper on its output; ALL_OUTPUTS replaces the per-display ones. */
void config_assign(Config *config, Wallpaper *wallpaper);
/* The wallpaper for an output, falling back to the ALL_OUTPUTS one, or NULL. */
const Wallpaper *config_find(const Config *config, const char *output);

gboolean parse_mode(const char *text, Mode *mode, GError **error);
gboolean parse_color(const char *text, guint32 *color, GError **error);
char *expand_path(const char *path); /* ~/x and relative paths to absolute */

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Config, config_free)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(Wallpaper, wallpaper_free)

/* ---- draw.c ---- */

/* Load an image the right way up, scaled down into a square box if box > 0. */
GdkPixbuf *load_image(const char *path, int box, GError **error);

/* Draw an image (or NULL) on a canvas the way the display will show it. zoom
 * shrinks the modes that use the image's real size, for the preview. */
GdkPixbuf *compose(GdkPixbuf *image, Mode mode, guint32 color, int width, int height,
                   double zoom);

/* Write a canvas as 32-bit pixels, which both X11 and Wayland take. */
void canvas_to_bgrx(const GdkPixbuf *canvas, guint8 *out);

/* ---- x11.c, wayland.c and background.c ---- */

gboolean apply_x11(const Config *config, GError **error);
/* Uses the built-in renderer, or swaybg if that fails or use_swaybg is set. */
gboolean apply_wayland(const Config *config, gboolean use_swaybg, GError **error);
/* The built-in renderer. Calls ready once the wallpaper is up, then keeps it there
 * until the compositor goes away. */
gboolean run_background(const Config *config, void (*ready)(gpointer), gpointer data,
                        GError **error);

/* ---- toolkit.c ---- */

/* window.c is built once per GTK version, as the plug-ins window-gtk3.so and
 * window-gtk4.so. Each exports run_window, which takes over config (backend may be
 * NULL) and returns the exit status. */
typedef int RunWindow(Config *config, const char *backend);
RunWindow run_window;

/* Load the plug-in for the preferred GTK version installed: 3, then 4. If *version
 * is not 0, only that one will do. Sets *version to the one that was loaded. */
RunWindow *load_window(int *version, GError **error);
