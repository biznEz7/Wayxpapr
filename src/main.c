/* Command line. */
#include "wayxpapr.h"

#include <locale.h>

static gboolean apply_config(const Config *config, const char *backend, GError **error)
{
    if (!backend)
        backend = config->backend;
    if (g_str_equal(backend, "auto")) {
        const char *wayland = g_getenv("WAYLAND_DISPLAY"), *x11 = g_getenv("DISPLAY");
        if (wayland && *wayland) {
            backend = "wayland";
        } else if (x11 && *x11) {
            backend = "x11";
        } else {
            g_set_error(error, WAYXPAPR_ERROR, 0,
                        "no graphical session found (run this from your desktop)");
            return FALSE;
        }
    }
    if (config->outputs->len == 0) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "no wallpaper saved yet in %s", config->path);
        return FALSE;
    }
    if (g_str_equal(backend, "x11"))
        return apply_x11(config, error);
    return apply_wayland(config, g_str_equal(backend, "swaybg"), error);
}

static gboolean set_image(Config *config, const char *image, const char *mode_text,
                          const char *color_text, const char *output, const char *backend,
                          GError **error)
{
    Mode mode = MODE_FILL;
    guint32 color = 0;
    if ((mode_text && !parse_mode(mode_text, &mode, error)) ||
        (color_text && !parse_color(color_text, &color, error)))
        return FALSE;
    g_autofree char *path = expand_path(image);
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "image not found: %s", image);
        return FALSE;
    }
    config_assign(config, wallpaper_new(output ? output : ALL_OUTPUTS, path, mode, color));
    return apply_config(config, backend, error) && config_save(config, config->path, error);
}

static int fail(const GError *error)
{
    g_printerr("wayxpapr: %s\n", error->message);
    return 1;
}

int main(int argc, char **argv)
{
    gboolean restore = FALSE, version = FALSE;
    int gtk = 0;
    g_autofree char *image = NULL, *mode = NULL, *color = NULL, *output = NULL;
    g_autofree char *path = NULL, *backend = NULL;
    const GOptionEntry entries[] = {
        {"restore", 0, 0, G_OPTION_ARG_NONE, &restore,
         "Put the saved wallpaper back, without a window", NULL},
        {"set", 0, 0, G_OPTION_ARG_FILENAME, &image,
         "Apply and save an image, without a window", "IMAGE"},
        {"mode", 0, 0, G_OPTION_ARG_STRING, &mode,
         "With --set: fill (default), fit, stretch, center, tile or solid", "MODE"},
        {"color", 0, 0, G_OPTION_ARG_STRING, &color,
         "With --set: background color (default: #000000)", "COLOR"},
        {"output", 0, 0, G_OPTION_ARG_STRING, &output,
         "With --set: one display, such as DP-1 (default: all)", "NAME"},
        {"config", 0, 0, G_OPTION_ARG_FILENAME, &path, "Use another config file", "FILE"},
        {"backend", 0, 0, G_OPTION_ARG_STRING, &backend,
         "How to set the wallpaper: auto (default), x11, wayland or swaybg", "NAME"},
        {"gtk", 0, 0, G_OPTION_ARG_INT, &gtk,
         "Use this GTK version for the window (default: 3 if installed, else 4)", "N"},
        {"version", 0, 0, G_OPTION_ARG_NONE, &version, "Show the version", NULL},
        G_OPTION_ENTRY_NULL,
    };

    setlocale(LC_ALL, "");
    g_autoptr(GError) error = NULL;
    g_autoptr(GOptionContext) context = g_option_context_new(NULL);
    g_option_context_set_summary(context, "Choose a wallpaper. Works on X11 and Wayland.");
    g_option_context_add_main_entries(context, entries, NULL);
    if (!g_option_context_parse(context, &argc, &argv, &error))
        return fail(error);
    if (argc > 1) {
        g_printerr("wayxpapr: unexpected argument '%s' (see --help)\n", argv[1]);
        return 1;
    }
    if (version) {
        if (load_window(&gtk, NULL))
            g_print("wayxpapr %s (using GTK %d)\n", WAYXPAPR_VERSION, gtk);
        else
            g_print("wayxpapr %s (no usable GTK found)\n", WAYXPAPR_VERSION);
        return 0;
    }
    if (backend && !g_strv_contains(backend_ids, backend)) {
        g_printerr("wayxpapr: --backend must be auto, x11, wayland or swaybg\n");
        return 1;
    }

    if (!path)
        path = g_build_filename(g_get_user_config_dir(), "wayxpapr", "config.ini", NULL);
    g_autoptr(Config) config = config_load(path, &error);
    if (!config)
        return fail(error);

    if (!image && !restore) {
        RunWindow *window = load_window(&gtk, &error);
        return window ? window(g_steal_pointer(&config), backend) : fail(error);
    }

    gboolean done = image ? set_image(config, image, mode, color, output, backend, &error)
                          : apply_config(config, backend, &error);
    return done ? 0 : fail(error);
}
