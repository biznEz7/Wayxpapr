/* Client side of two small Wayland protocols: wlr-layer-shell, which puts a surface
 * behind all windows, and viewporter, which maps its pixels onto a scaled display.
 * Written by hand so the build needs neither wayland-scanner nor wayland-protocols. */
#pragma once

#include <wayland-client.h>

struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct wp_viewporter;
struct wp_viewport;

extern const struct wl_interface zwlr_layer_shell_v1_interface;
extern const struct wl_interface zwlr_layer_surface_v1_interface;
extern const struct wl_interface wp_viewporter_interface;
extern const struct wl_interface wp_viewport_interface;

enum { LAYER_BACKGROUND = 0 };
enum { ANCHOR_ALL_EDGES = 1 | 2 | 4 | 8 };

struct zwlr_layer_surface_v1_listener {
    void (*configure)(void *data, struct zwlr_layer_surface_v1 *surface, uint32_t serial,
                      uint32_t width, uint32_t height);
    void (*closed)(void *data, struct zwlr_layer_surface_v1 *surface);
};

struct zwlr_layer_surface_v1 *layer_shell_get_surface(struct zwlr_layer_shell_v1 *shell,
                                                      struct wl_surface *surface,
                                                      struct wl_output *output, uint32_t layer,
                                                      const char *name_space);
void layer_surface_add_listener(struct zwlr_layer_surface_v1 *surface,
                                const struct zwlr_layer_surface_v1_listener *listener,
                                void *data);
void layer_surface_set_anchor(struct zwlr_layer_surface_v1 *surface, uint32_t edges);
void layer_surface_set_exclusive_zone(struct zwlr_layer_surface_v1 *surface, int32_t zone);
void layer_surface_ack_configure(struct zwlr_layer_surface_v1 *surface, uint32_t serial);
void layer_surface_destroy(struct zwlr_layer_surface_v1 *surface);

struct wp_viewport *viewporter_get_viewport(struct wp_viewporter *viewporter,
                                            struct wl_surface *surface);
void viewport_set_destination(struct wp_viewport *viewport, int32_t width, int32_t height);
void viewport_destroy(struct wp_viewport *viewport);
