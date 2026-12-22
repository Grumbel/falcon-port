/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model_raster.h"

#include <stdlib.h>

typedef struct {
    int x, y;
} Point;

static Point midpoint(Point a, Point b)
{
    return (Point){(a.x + b.x) / 2, (a.y + b.y) / 2};
}

// 177c:2273 splits each half of a rounded quad in screen space. Every
// midpoint is rounded separately. The start is already in the output.
static Point *curve(Point *out, unsigned depth, Point a, Point b, Point c, Point d)
{
    if (!depth) {
        *out++ = b;
        *out++ = c;
        *out++ = d;
        return out;
    }
    Point m = midpoint(b, c);
    out = curve(out, depth - 1, a, midpoint(a, b), midpoint(b, m), m);
    return curve(out, depth - 1, m, midpoint(m, c), midpoint(c, d), d);
}

// 7dbd:2267 in the captured VGA driver walks the major axis, taking
// the minor step on a tie. The caller has sorted endpoints by Y.
static void segment(Point a, Point b, ModelSpans *s)
{
    if (a.y > b.y) {
        Point tmp = a;
        a = b;
        b = tmp;
    }
    s->top = a.y;
    s->bottom = b.y;
    int dx = abs(b.x - a.x), dy = b.y - a.y, step = a.x <= b.x ? 1 : -1;
    int major = dx >= dy ? dx : dy, minor = dx >= dy ? dy : dx;
    int error = 2 * minor - major;
    int start = a.x;
    for (int i = 0; i <= major; ++i) {
        bool advance = error >= 0;
        bool next_row = dy > dx || advance;
        if (next_row || i == major) {
            s->edge[a.y][0] = start;
            s->edge[a.y][1] = a.x;
        }
        if (dx >= dy || advance)
            a.x += step;
        if (next_row) {
            ++a.y;
            start = a.x;
        }
        if (advance)
            error -= 2 * major;
        error += 2 * minor;
    }
}

bool model_raster(const ModelPacket *packet, unsigned subdivision, ModelSpans *s)
{
    Point p[MODEL_CLIP_LIMIT + 1];
    unsigned n = packet->count;
    if (n < 2 || n > MODEL_CLIP_LIMIT)
        return false;
    int left = 320, right = 0;
    for (unsigned i = 0; i < n; ++i) {
        p[i] = (Point){packet->points[i].x, packet->points[i].y};
        if (p[i].x < 0 || p[i].x >= 320 || p[i].y < 0 || p[i].y >= MODEL_ROWS)
            return false;
    }
    if (n == 2) {
        segment(p[0], p[1], s);
        return true;
    }
    if (subdivision && !packet->clipped && (packet->flags & 0x0e00) == 0x400) {
        if (n != 4 || subdivision > 3)
            return false;
        Point a = p[0], b = p[1], c = p[2], d = p[3];
        Point start = midpoint(a, b), end = midpoint(c, d);
        p[0] = start;
        Point *cursor = curve(p + 1, subdivision, start, b, c, end);
        cursor = curve(cursor, subdivision, end, d, a, start);
        n = cursor - p - 1;
    }
    // 177c:27f0 keeps one X per edge direction. Later edges overwrite
    // earlier ones, including on concave polygons. Bottom is excluded
    // unless the entire face projects to a single row.
    s->top = MODEL_ROWS;
    s->bottom = -1;
    for (unsigned i = 0; i < n; ++i) {
        Point a = p[i], b = p[(i + 1) % n];
        if (a.x < left)
            left = a.x;
        if (a.x > right)
            right = a.x;
        if (a.y < s->top)
            s->top = a.y;
        if (a.y > s->bottom)
            s->bottom = a.y;
        if (a.y == b.y)
            continue;
        int side = a.y > b.y;
        if (side) {
            Point tmp = a;
            a = b;
            b = tmp;
        }
        int x = a.x * 65536, step = (b.x - a.x) * 65536 / (b.y - a.y);
        for (int y = a.y; y < b.y; ++y, x += step)
            s->edge[y][side] = x >> 16;
    }
    if (s->bottom == s->top) {
        s->edge[s->top][0] = left;
        s->edge[s->top][1] = right;
    } else
        --s->bottom;
    return true;
}
