/* The config file, ~/.config/wayxpapr/config.ini. */
#include "wayxpapr.h"

#include <stdlib.h>
#include <string.h>

/* These are the names swaybg uses, except "solid" (swaybg: solid_color). */
const char *const mode_ids[N_MODES + 1] = {
    "fill", "fit", "stretch", "center", "tile", "solid", NULL,
};

const char *const backend_ids[] = {"auto", "x11", "wayland", "swaybg", NULL};

Wallpaper *wallpaper_new(const char *output, const char *file, Mode mode, guint32 color)
{
    Wallpaper *wallpaper = g_new0(Wallpaper, 1);
    wallpaper->output = g_strdup(output);
    wallpaper->file = g_strdup(file ? file : "");
    wallpaper->mode = mode;
    wallpaper->color = color;
    return wallpaper;
}

void wallpaper_free(Wallpaper *wallpaper)
{
    if (!wallpaper)
        return;
    g_free(wallpaper->output);
    g_free(wallpaper->file);
    g_free(wallpaper);
}

static Config *config_new(const char *path)
{
    Config *config = g_new0(Config, 1);
    config->path = g_strdup(path);
    config->folder = g_strdup("");
    config->backend = g_strdup("auto");
    config->outputs = g_ptr_array_new_with_free_func((GDestroyNotify)wallpaper_free);
    return config;
}

Config *config_copy(const Config *config)
{
    Config *copy = config_new(config->path);
    g_free(copy->folder);
    copy->folder = g_strdup(config->folder);
    g_free(copy->backend);
    copy->backend = g_strdup(config->backend);
    for (guint i = 0; i < config->outputs->len; i++) {
        const Wallpaper *w = g_ptr_array_index(config->outputs, i);
        g_ptr_array_add(copy->outputs, wallpaper_new(w->output, w->file, w->mode, w->color));
    }
    return copy;
}

void config_free(Config *config)
{
    if (!config)
        return;
    g_free(config->path);
    g_free(config->folder);
    g_free(config->backend);
    g_ptr_array_unref(config->outputs);
    g_free(config);
}

gboolean parse_mode(const char *text, Mode *mode, GError **error)
{
    for (int i = 0; i < N_MODES; i++) {
        if (g_ascii_strcasecmp(text, mode_ids[i]) == 0) {
            *mode = i;
            return TRUE;
        }
    }
    g_autofree char *known = g_strjoinv(", ", (char **)mode_ids);
    g_set_error(error, WAYXPAPR_ERROR, 0, "unknown mode '%s' (use %s)", text, known);
    return FALSE;
}

gboolean parse_color(const char *text, guint32 *color, GError **error)
{
    const char *digits = *text == '#' ? text + 1 : text;
    gboolean valid = strlen(digits) == 6;
    for (const char *c = digits; valid && *c; c++)
        valid = g_ascii_isxdigit(*c);
    if (!valid) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "'%s' is not a color like #1a2b3c", text);
        return FALSE;
    }
    *color = strtoul(digits, NULL, 16);
    return TRUE;
}

char *expand_path(const char *path)
{
    if (path[0] == '~' && (path[1] == '/' || path[1] == '\0'))
        return g_build_filename(g_get_home_dir(), path + 1, NULL);
    return g_canonicalize_filename(path, NULL);
}

/* Values are read and written raw: GKeyFile's own escapes would change paths. */
static char *read_value(GKeyFile *file, const char *group, const char *key,
                        const char *fallback)
{
    char *value = g_key_file_get_value(file, group, key, NULL);
    return value ? g_strstrip(value) : g_strdup(fallback);
}

static gboolean read_output(Config *config, GKeyFile *file, const char *group, GError **error)
{
    g_autofree char *output = g_strstrip(g_strdup(group + strlen("output:")));
    g_autofree char *image = read_value(file, group, "file", "");
    g_autofree char *mode_text = read_value(file, group, "mode", "fill");
    g_autofree char *color_text = read_value(file, group, "color", "#000000");
    Mode mode;
    guint32 color;
    if (!parse_mode(mode_text, &mode, error) || !parse_color(color_text, &color, error)) {
        g_prefix_error(error, "%s: ", config->path);
        return FALSE;
    }
    g_ptr_array_add(config->outputs, wallpaper_new(output, image, mode, color));
    return TRUE;
}

Config *config_load(const char *path, GError **error)
{
    g_autoptr(Config) config = config_new(path);
    g_autoptr(GKeyFile) file = g_key_file_new();
    GError *problem = NULL;

    if (!g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, &problem)) {
        if (g_error_matches(problem, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
            g_error_free(problem);
            return g_steal_pointer(&config); /* nothing saved yet */
        }
        g_propagate_prefixed_error(error, problem, "can't read %s: ", path);
        return NULL;
    }

    g_free(config->folder);
    config->folder = read_value(file, "settings", "folder", "");
    g_free(config->backend);
    config->backend = read_value(file, "settings", "backend", "auto");
    if (!g_strv_contains(backend_ids, config->backend)) {
        g_set_error(error, WAYXPAPR_ERROR, 0,
                    "%s: backend must be auto, x11, wayland or swaybg, not '%s'", path,
                    config->backend);
        return NULL;
    }

    g_auto(GStrv) groups = g_key_file_get_groups(file, NULL);
    for (char **group = groups; *group; group++) {
        if (g_str_has_prefix(*group, "output:") && !read_output(config, file, *group, error))
            return NULL;
    }
    return g_steal_pointer(&config);
}

gboolean config_save(const Config *config, const char *path, GError **error)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_key_file_set_value(file, "settings", "folder", config->folder);
    g_key_file_set_value(file, "settings", "backend", config->backend);
    for (guint i = 0; i < config->outputs->len; i++) {
        const Wallpaper *w = g_ptr_array_index(config->outputs, i);
        if (strpbrk(w->file, "\r\n")) {
            g_set_error(error, WAYXPAPR_ERROR, 0, "the file name contains a line break");
            return FALSE;
        }
        g_autofree char *group = g_strconcat("output:", w->output, NULL);
        g_autofree char *color = g_strdup_printf("#%06x", w->color);
        g_key_file_set_value(file, group, "file", w->file);
        g_key_file_set_value(file, group, "mode", mode_ids[w->mode]);
        g_key_file_set_value(file, group, "color", color);
    }

    /* Write through a symlink, so a config kept in a dotfiles repo stays linked. */
    char *resolved = realpath(path, NULL);
    g_autofree char *target = g_strdup(resolved ? resolved : path);
    free(resolved);

    g_autofree char *folder = g_path_get_dirname(target);
    g_mkdir_with_parents(folder, 0755); /* a failure shows up in the next step */
    gsize length;
    g_autofree char *text = g_key_file_to_data(file, &length, NULL);
    return g_file_set_contents(target, text, length, error);
}

void config_assign(Config *config, Wallpaper *wallpaper)
{
    if (g_str_equal(wallpaper->output, ALL_OUTPUTS))
        g_ptr_array_set_size(config->outputs, 0);
    for (guint i = 0; i < config->outputs->len; i++) {
        const Wallpaper *old = g_ptr_array_index(config->outputs, i);
        if (g_str_equal(old->output, wallpaper->output)) {
            g_ptr_array_remove_index(config->outputs, i);
            break;
        }
    }
    g_ptr_array_add(config->outputs, wallpaper);
}

const Wallpaper *config_find(const Config *config, const char *output)
{
    const Wallpaper *fallback = NULL;
    for (guint i = 0; i < config->outputs->len; i++) {
        const Wallpaper *w = g_ptr_array_index(config->outputs, i);
        if (g_str_equal(w->output, output))
            return w;
        if (g_str_equal(w->output, ALL_OUTPUTS))
            fallback = w;
    }
    return fallback;
}
