#include "layer-shell.h"

#include <stddef.h>

/* The order of the messages is part of each protocol: it gives their numbers. */

static const struct wl_interface *no_types[4];

static const struct wl_interface *layer_shell_types[] = {
    &zwlr_layer_surface_v1_interface, &wl_surface_interface, &wl_output_interface, NULL, NULL,
};
static const struct wl_message layer_shell_requests[] = {
    {"get_layer_surface", "no?ous", layer_shell_types},
};
const struct wl_interface zwlr_layer_shell_v1_interface = {
    "zwlr_layer_shell_v1", 1, 1, layer_shell_requests, 0, NULL,
};

enum {
    SURFACE_SET_ANCHOR = 1,
    SURFACE_SET_EXCLUSIVE_ZONE = 2,
    SURFACE_ACK_CONFIGURE = 6,
    SURFACE_DESTROY = 7,
};
static const struct wl_message layer_surface_requests[] = {
    {"set_size", "uu", no_types},
    {"set_anchor", "u", no_types},
    {"set_exclusive_zone", "i", no_types},
    {"set_margin", "iiii", no_types},
    {"set_keyboard_interactivity", "u", no_types},
    {"get_popup", "o", no_types},
    {"ack_configure", "u", no_types},
    {"destroy", "", no_types},
};
static const struct wl_message layer_surface_events[] = {
    {"configure", "uuu", no_types},
    {"closed", "", no_types},
};
const struct wl_interface zwlr_layer_surface_v1_interface = {
    "zwlr_layer_surface_v1", 1, 8, layer_surface_requests, 2, layer_surface_events,
};

static const struct wl_interface *viewporter_types[] = {
    &wp_viewport_interface, &wl_surface_interface,
};
enum { VIEWPORTER_GET_VIEWPORT = 1 };
static const struct wl_message viewporter_requests[] = {
    {"destroy", "", no_types},
    {"get_viewport", "no", viewporter_types},
};
const struct wl_interface wp_viewporter_interface = {
    "wp_viewporter", 1, 2, viewporter_requests, 0, NULL,
};

enum { VIEWPORT_DESTROY = 0, VIEWPORT_SET_DESTINATION = 2 };
static const struct wl_message viewport_requests[] = {
    {"destroy", "", no_types},
    {"set_source", "ffff", no_types},
    {"set_destination", "ii", no_types},
};
const struct wl_interface wp_viewport_interface = {
    "wp_viewport", 1, 3, viewport_requests, 0, NULL,
};

/* Send a request that creates no object. */
#define SEND(object, opcode, flags, ...)                                                       \
    wl_proxy_marshal_flags((struct wl_proxy *)(object), opcode, NULL,                          \
                           wl_proxy_get_version((struct wl_proxy *)(object)),                  \
                           flags __VA_OPT__(, ) __VA_ARGS__)

struct zwlr_layer_surface_v1 *layer_shell_get_surface(struct zwlr_layer_shell_v1 *shell,
                                                      struct wl_surface *surface,
                                                      struct wl_output *output, uint32_t layer,
                                                      const char *name_space)
{
    struct wl_proxy *proxy = (struct wl_proxy *)shell;
    return (struct zwlr_layer_surface_v1 *)wl_proxy_marshal_flags(
        proxy, 0, &zwlr_layer_surface_v1_interface, wl_proxy_get_version(proxy), 0, NULL,
        surface, output, layer, name_space);
}

void layer_surface_add_listener(struct zwlr_layer_surface_v1 *surface,
                                const struct zwlr_layer_surface_v1_listener *listener,
                                void *data)
{
    wl_proxy_add_listener((struct wl_proxy *)surface, (void (**)(void))listener, data);
}

void layer_surface_set_anchor(struct zwlr_layer_surface_v1 *surface, uint32_t edges)
{
    SEND(surface, SURFACE_SET_ANCHOR, 0, edges);
}

void layer_surface_set_exclusive_zone(struct zwlr_layer_surface_v1 *surface, int32_t zone)
{
    SEND(surface, SURFACE_SET_EXCLUSIVE_ZONE, 0, zone);
}

void layer_surface_ack_configure(struct zwlr_layer_surface_v1 *surface, uint32_t serial)
{
    SEND(surface, SURFACE_ACK_CONFIGURE, 0, serial);
}

void layer_surface_destroy(struct zwlr_layer_surface_v1 *surface)
{
    SEND(surface, SURFACE_DESTROY, WL_MARSHAL_FLAG_DESTROY);
}

struct wp_viewport *viewporter_get_viewport(struct wp_viewporter *viewporter,
                                            struct wl_surface *surface)
{
    struct wl_proxy *proxy = (struct wl_proxy *)viewporter;
    return (struct wp_viewport *)wl_proxy_marshal_flags(
        proxy, VIEWPORTER_GET_VIEWPORT, &wp_viewport_interface, wl_proxy_get_version(proxy), 0,
        NULL, surface);
}

void viewport_set_destination(struct wp_viewport *viewport, int32_t width, int32_t height)
{
    SEND(viewport, VIEWPORT_SET_DESTINATION, 0, width, height);
}

void viewport_destroy(struct wp_viewport *viewport)
{
    SEND(viewport, VIEWPORT_DESTROY, WL_MARSHAL_FLAG_DESTROY);
}
