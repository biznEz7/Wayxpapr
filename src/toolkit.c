/* Picks the GTK version when the program starts. */
#include "wayxpapr.h"

#include <dlfcn.h>

static const int preference[] = {3, 4};

RunWindow *load_window(int *version, GError **error)
{
    /* The plug-ins are in ../lib/wayxpapr once installed, or next to the program
     * in the build folder. Going by the program's own place keeps it movable. */
    g_autofree char *program = g_file_read_link("/proc/self/exe", error);
    if (!program)
        return NULL;
    g_autofree char *bin = g_path_get_dirname(program);
    g_autofree char *installed = g_build_filename(bin, "..", "lib", "wayxpapr", NULL);
    const char *const folders[] = {installed, bin};

    g_autoptr(GString) problems = g_string_new(NULL);
    for (gsize i = 0; i < G_N_ELEMENTS(preference); i++) {
        if (*version && *version != preference[i])
            continue;
        g_autofree char *name = g_strdup_printf("window-gtk%d.so", preference[i]);
        for (gsize j = 0; j < G_N_ELEMENTS(folders); j++) {
            g_autofree char *path = g_build_filename(folders[j], name, NULL);
            if (!g_file_test(path, G_FILE_TEST_EXISTS))
                continue;
            /* This fails, harmlessly, when that GTK version is not installed. */
            void *plugin = dlopen(path, RTLD_NOW | RTLD_LOCAL);
            RunWindow *window = plugin ? (RunWindow *)dlsym(plugin, "run_window") : NULL;
            if (window) {
                *version = preference[i];
                return window;
            }
            const char *reason = dlerror();
            g_string_append_printf(problems, "\n  GTK %d: %s", preference[i],
                                   reason ? reason : "can't be loaded");
        }
    }
    if (*version)
        g_set_error(error, WAYXPAPR_ERROR, 0,
                    "GTK %d is not available; install it, then run 'make install' again%s",
                    *version, problems->str);
    else
        g_set_error(error, WAYXPAPR_ERROR, 0,
                    "no usable GTK found; install gtk3 or gtk4, then run 'make install' again%s",
                    problems->str);
    return NULL;
}
