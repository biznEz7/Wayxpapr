/* Scaling and placing images, shared by the X11 backend and the preview. */
#include "wayxpapr.h"

#include <math.h>

GdkPixbuf *load_image(const char *path, int box, GError **error)
{
    g_autoptr(GdkPixbuf) image =
        box > 0 ? gdk_pixbuf_new_from_file_at_scale(path, box, box, TRUE, error)
                : gdk_pixbuf_new_from_file(path, error);
    return image ? gdk_pixbuf_apply_embedded_orientation(image) : NULL;
}

void canvas_to_bgrx(const GdkPixbuf *canvas, guint8 *out)
{
    int width = gdk_pixbuf_get_width(canvas), height = gdk_pixbuf_get_height(canvas);
    int stride = gdk_pixbuf_get_rowstride(canvas);
    const guint8 *source = gdk_pixbuf_read_pixels(canvas);
    for (int row = 0; row < height; row++) {
        const guint8 *in = source + (gsize)row * stride;
        for (int column = 0; column < width; column++, in += 3) {
            *out++ = in[2];
            *out++ = in[1];
            *out++ = in[0];
            *out++ = 0xff;
        }
    }
}

GdkPixbuf *compose(GdkPixbuf *image, Mode mode, guint32 color, int width, int height,
                   double zoom)
{
    GdkPixbuf *canvas = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
    if (!canvas)
        return NULL; /* not enough memory */
    gdk_pixbuf_fill(canvas, color << 8 | 0xff);
    if (!image || mode == MODE_SOLID)
        return canvas;

    double iw = gdk_pixbuf_get_width(image), ih = gdk_pixbuf_get_height(image);
    double sx = zoom, sy = zoom; /* center and tile */
    if (mode == MODE_STRETCH) {
        sx = width / iw;
        sy = height / ih;
    } else if (mode == MODE_FILL) {
        sx = sy = MAX(width / iw, height / ih);
    } else if (mode == MODE_FIT) {
        sx = sy = MIN(width / iw, height / ih);
    }
    int w = MAX(1, (int)lround(iw * sx)), h = MAX(1, (int)lround(ih * sy));
    sx = w / iw;
    sy = h / ih;

    int x = mode == MODE_TILE ? 0 : (int)floor((width - w) / 2.0);
    int y = mode == MODE_TILE ? 0 : (int)floor((height - h) / 2.0);
    int left = MAX(0, x), top = MAX(0, y);
    int shown_w = MIN(width, x + w) - left, shown_h = MIN(height, y + h) - top;
    gdk_pixbuf_composite(image, canvas, left, top, shown_w, shown_h, x, y, sx, sy,
                         GDK_INTERP_BILINEAR, 255);

    if (mode == MODE_TILE) {
        /* Double the covered area each time, so tiny tiles stay fast. */
        while (shown_w < width) {
            int step = MIN(shown_w, width - shown_w);
            gdk_pixbuf_copy_area(canvas, 0, 0, step, shown_h, canvas, shown_w, 0);
            shown_w += step;
        }
        while (shown_h < height) {
            int step = MIN(shown_h, height - shown_h);
            gdk_pixbuf_copy_area(canvas, 0, 0, width, step, canvas, 0, shown_h);
            shown_h += step;
        }
    }
    return canvas;
}
