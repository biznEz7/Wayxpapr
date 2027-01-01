/* X11 backend: paints the root window directly. */
#include "wayxpapr.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>

static int x_errors;

static int count_error(Display *display, XErrorEvent *event)
{
    (void)display;
    (void)event;
    x_errors++;
    return 0;
}

static Pixmap old_pixmap(Display *display, Window root, Atom atom)
{
    Atom type;
    int format;
    unsigned long count, left;
    unsigned char *data = NULL;
    Pixmap pixmap = None;

    XGetWindowProperty(display, root, atom, 0, 1, False, XA_PIXMAP, &type, &format, &count,
                       &left, &data);
    if (data) {
        if (type == XA_PIXMAP && format == 32 && count == 1)
            pixmap = *(Pixmap *)data;
        XFree(data);
    }
    return pixmap;
}

static gboolean put_canvas(Display *display, Drawable target, GC gc, GdkPixbuf *canvas, int x,
                           int y)
{
    int screen = DefaultScreen(display);
    int width = gdk_pixbuf_get_width(canvas), height = gdk_pixbuf_get_height(canvas);
    g_autofree guint8 *pixels = g_malloc((gsize)width * height * 4);
    canvas_to_bgrx(canvas, pixels);

    XImage *image = XCreateImage(display, DefaultVisual(display, screen),
                                 DefaultDepth(display, screen), ZPixmap, 0, (char *)pixels,
                                 width, height, 32, width * 4);
    if (!image)
        return FALSE;
    image->byte_order = LSBFirst; /* Xlib converts if the server differs */
    gboolean usable = image->bits_per_pixel == 32;
    if (usable)
        XPutImage(display, target, gc, image, 0, 0, x, y, width, height);
    image->data = NULL; /* ours to free */
    XDestroyImage(image);
    return usable;
}

/* Draw one display's wallpaper. images caches by path; unreadable ones are NULL. */
static gboolean paint_monitor(Display *display, Pixmap pixmap, GC gc, const Config *config,
                              const char *name, int x, int y, int width, int height,
                              GHashTable *images)
{
    const Wallpaper *wallpaper = config_find(config, name);
    if (!wallpaper)
        return TRUE;

    GdkPixbuf *image = NULL;
    if (wallpaper->mode != MODE_SOLID) {
        if (!g_hash_table_contains(images, wallpaper->file)) {
            g_autoptr(GError) problem = NULL;
            g_autofree char *path = expand_path(wallpaper->file);
            GdkPixbuf *loaded = load_image(path, 0, &problem);
            if (!loaded)
                g_printerr("wayxpapr: %s; using the background color\n",
                           problem ? problem->message : "can't load the image");
            g_hash_table_insert(images, wallpaper->file, loaded);
        }
        image = g_hash_table_lookup(images, wallpaper->file);
    }
    g_autoptr(GdkPixbuf) canvas =
        compose(image, wallpaper->mode, wallpaper->color, width, height, 1.0);
    return canvas && put_canvas(display, pixmap, gc, canvas, x, y);
}

static void unref_image(gpointer image)
{
    if (image)
        g_object_unref(image);
}

static gboolean paint(Display *display, const Config *config, GError **error)
{
    int screen = DefaultScreen(display), depth = DefaultDepth(display, screen);
    int width = DisplayWidth(display, screen), height = DisplayHeight(display, screen);
    Window root = RootWindow(display, screen);

    if ((depth != 24 && depth != 32) || DefaultVisual(display, screen)->red_mask != 0xff0000) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "a %d-bit X screen is not supported", depth);
        return FALSE;
    }

    Pixmap pixmap = XCreatePixmap(display, root, width, height, depth);
    GC gc = XCreateGC(display, pixmap, 0, NULL);
    XSetForeground(display, gc, BlackPixel(display, screen));
    XFillRectangle(display, pixmap, gc, 0, 0, width, height);

    g_autoptr(GHashTable) images =
        g_hash_table_new_full(g_str_hash, g_str_equal, NULL, unref_image);
    gboolean painted = TRUE;
    int count = 0;
    XRRMonitorInfo *monitors = XRRGetMonitors(display, root, True, &count);
    for (int i = 0; i < count; i++) {
        const XRRMonitorInfo *m = &monitors[i];
        char *name = m->name ? XGetAtomName(display, m->name) : NULL;
        painted = painted && paint_monitor(display, pixmap, gc, config, name ? name : "", m->x,
                                           m->y, m->width, m->height, images);
        if (name)
            XFree(name);
    }
    if (monitors)
        XRRFreeMonitors(monitors);
    if (count <= 0)
        painted = paint_monitor(display, pixmap, gc, config, "", 0, 0, width, height, images);

    XFreeGC(display, gc);
    XSync(display, False);
    if (!painted || x_errors) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "the X server rejected the wallpaper");
        return FALSE;
    }

    /* Publish the pixmap for compositors and transparent terminals, then free the
     * previous one. This is the convention nitrogen and feh follow too. */
    Atom root_atom = XInternAtom(display, "_XROOTPMAP_ID", False);
    Atom eset_atom = XInternAtom(display, "ESETROOT_PMAP_ID", False);
    Pixmap old = old_pixmap(display, root, root_atom);
    gboolean ours_to_free = old != None && old == old_pixmap(display, root, eset_atom);
    XChangeProperty(display, root, root_atom, XA_PIXMAP, 32, PropModeReplace,
                    (unsigned char *)&pixmap, 1);
    XChangeProperty(display, root, eset_atom, XA_PIXMAP, 32, PropModeReplace,
                    (unsigned char *)&pixmap, 1);
    XSetWindowBackgroundPixmap(display, root, pixmap);
    XClearWindow(display, root);
    if (ours_to_free)
        XKillClient(display, old);
    XSetCloseDownMode(display, RetainPermanent); /* the pixmap outlives us */
    XSync(display, False);
    return TRUE;
}

gboolean apply_x11(const Config *config, GError **error)
{
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        g_set_error(error, WAYXPAPR_ERROR, 0, "can't open the X display '%s'",
                    XDisplayName(NULL));
        return FALSE;
    }
    x_errors = 0;
    XSetErrorHandler(count_error);
    gboolean painted = paint(display, config, error);
    XCloseDisplay(display);
    return painted;
}
