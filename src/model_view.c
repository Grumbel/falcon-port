/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model_view.h"
#include <stdlib.h>

unsigned model_level(const Model *m, unsigned range, int detail)
{
    unsigned i = 0;
    while (detail > 1 && i < m->count && (m->levels[i].mode & 0x1000)) {
        ++i;
        if (i < m->count && m->levels[i].distance == 0xffff)
            break;
    }
    while (i < m->count && range > m->levels[i].distance)
        ++i;
    return i;
}

// The guest accumulates three signed products in DX:AX, then doubles
// the result and keeps the high word, saturating on signed overflow.
static int rotate(const ModelCamera *c, ModelPoint p, int i)
{
    int32_t dot =
        (int32_t)((uint32_t)((int)p.x * c->basis[0][i]) + (uint32_t)((int)p.y * c->basis[1][i]) +
                  (uint32_t)((int)p.z * c->basis[2][i]));
    if (dot >= 0x40000000)
        return 32767;
    if (dot < -0x40000000)
        return -32767;
    return dot >> 15;
}

unsigned model_octant(const ModelCamera *c, const ModelPoint helpers[4])
{
    unsigned result = 0;
    for (int j = 0; j < 3; ++j) {
        uint32_t dot = 0;
        for (int i = 0; i < 3; ++i) {
            int16_t pivot = rotate(c, helpers[0], i) + c->translation[i];
            dot += pivot * rotate(c, helpers[j + 1], i);
        }
        if (dot & 0x80000000u)
            result |= 1u << j;
    }
    return result;
}

static ModelProjection project(const ModelCamera *c, ModelProjection p)
{
    int x = p.xyz[0], y = p.xyz[1], z = p.xyz[2];
    if (z < 2)
        p.clip = 1;
    else {
        int half = z / 2;
        p.clip = (x < -half ? 2 : x > half ? 4 : 0) | (y < -half ? 8 : y > half ? 16 : 0);
        if (!p.clip) {
            p.x = c->cx + x * c->focal / z;
            p.y = c->cy + y * c->focal / z;
            p.clip = p.y < c->top ? 32 : p.y > c->bottom ? 64 : 0;
        }
    }
    return p;
}

ModelProjection model_project(const ModelCamera *c, ModelPoint point, bool helper)
{
    ModelProjection p = {0};
    for (int i = 0; i < 3; ++i)
        p.xyz[i] = rotate(c, point, i) + (helper ? 0 : c->translation[i]);
    if (helper)
        return p;
    return project(c, p);
}

// 177c:a0dc tests the first two edges against the second point. The
// guest scales all three components together (47b7), dropping fractional
// bits toward zero. This matters for nearly edge-on faces.
static bool backface(const ModelProjection *p)
{
    int16_t u[3], v[3];
    for (int i = 0; i < 3; ++i) {
        u[i] = p[1].xyz[i] - p[0].xyz[i];
        v[i] = p[2].xyz[i] - p[1].xyz[i];
    }
    int normal[3], peak = 0;
    for (int i = 0; i < 3; ++i) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        normal[i] = u[j] * v[k] - u[k] * v[j];
        if (abs(normal[i]) > peak)
            peak = abs(normal[i]);
    }
    int divisor = 1;
    if (peak >= 0x4000) {
        divisor = 4;
        for (int high = peak >> 16; high > 1; high >>= 1)
            divisor *= 2;
    }
    uint32_t dot = 0;
    for (int i = 0; i < 3; ++i)
        dot += p[1].xyz[i] * (normal[i] / divisor);
    return dot & 0x80000000u;
}

enum { NEAR_Z = 1, LEFT = 2, RIGHT = 4, UP = 8, DOWN = 16, TOP_ROW = 32, BOTTOM_ROW = 64 };

static int interpolate(int a, int b, int t, int span)
{
    return ((int64_t)(b - a) * t + (int64_t)a * span) / span;
}

// a lies outside, b inside. Camera planes interpolate before division,
// viewport rows truncate the displacement before adding the start X.
static bool intersect(const ModelCamera *c, unsigned plane, const ModelProjection *a,
                      const ModelProjection *b, bool reverse_line, ModelProjection *out)
{
    ModelProjection p = {0};
    if (plane >= TOP_ROW) {
        if (reverse_line) {
            const ModelProjection *tmp = a;
            a = b;
            b = tmp;
        }
        p.y = plane == TOP_ROW ? c->top : c->bottom;
        if (b->y == a->y)
            return false;
        p.x = a->x + (int64_t)(b->x - a->x) * (p.y - a->y) / (b->y - a->y);
    } else if (plane == NEAR_Z) {
        if (b->xyz[2] == a->xyz[2])
            return false;
        p.xyz[2] = 2;
        for (int i = 0; i < 2; ++i)
            p.xyz[i] = interpolate(a->xyz[i], b->xyz[i], 2 - a->xyz[2], b->xyz[2] - a->xyz[2]);
        p = project(c, p);
    } else {
        // Solve z = +/-2k for k = x or y. Use the larger delta of
        // k and z to interpolate the remaining axis, reducing roundoff.
        int k = plane == UP || plane == DOWN;
        int sign = plane == UP || plane == LEFT ? -2 : 2;
        int u = a->xyz[k], v = b->xyz[k], z = a->xyz[2], w = b->xyz[2];
        int delta = v - u, depth = w - z, denom = depth - sign * delta;
        if (!denom)
            return false;
        if (denom > 32767)
            denom = 32767;
        if (denom < -32768)
            denom = -32767;
        p.xyz[k] = (u * w - v * z) / denom;
        p.xyz[2] = sign * p.xyz[k];
        int axis = abs(delta) >= abs(depth) ? k : 2;
        p.xyz[1 - k] = interpolate(a->xyz[1 - k], b->xyz[1 - k], p.xyz[axis] - a->xyz[axis],
                                   b->xyz[axis] - a->xyz[axis]);
        if (p.xyz[2] < 2)
            return false;
        p = project(c, p);
    }
    *out = p;
    return true;
}

static bool clip(const ModelCamera *c, ModelPacket packet, ModelProjection *in, bool near,
                 ModelEmit emit, void *user)
{
    static const unsigned planes[] = {NEAR_Z, UP, DOWN, LEFT, RIGHT, TOP_ROW, BOTTOM_ROW};
    ModelProjection scratch[MODEL_CLIP_LIMIT], *out = scratch;
    unsigned n = packet.count;
    bool line = n == 2;
    for (unsigned k = 0; k < sizeof(planes) / sizeof(*planes); ++k) {
        unsigned plane = planes[k], any = 0, all = ~0u;
        for (unsigned j = 0; j < n; ++j) {
            any |= in[j].clip;
            all &= in[j].clip;
        }
        // The slow near path visits the second endpoint of every edge,
        // rotating even untouched polygons when any mesh point is behind.
        if (all)
            return true;
        bool rotate = plane == NEAR_Z && near && !line;
        if (!any && !rotate)
            break;
        if (!(any & plane) && !rotate)
            continue;
        packet.clipped |= (any & plane) != 0;
        if (line) {
            unsigned outside = (in[0].clip & plane) ? 0 : 1;
            ModelProjection p;
            if (!intersect(c, plane, &in[outside], &in[1 - outside], outside, &p))
                return false;
            if (plane == NEAR_Z && outside)
                in[1] = in[0];
            in[plane == NEAR_Z ? 0 : outside] = p;
            continue;
        }
        unsigned count = 0;
        for (unsigned j = 0; j < n; ++j) {
            const ModelProjection *a = &in[j], *b = &in[(j + 1) % n];
            if ((a->clip ^ b->clip) & plane) {
                bool first = a->clip & plane;
                if (count == MODEL_CLIP_LIMIT ||
                    !intersect(c, plane, first ? a : b, first ? b : a, false, &out[count++]))
                    return false;
            }
            if (!(b->clip & plane)) {
                if (count == MODEL_CLIP_LIMIT)
                    return false;
                out[count++] = *b;
            }
        }
        if (count < 3)
            return true;
        n = count;
        ModelProjection *tmp = out;
        out = in;
        in = tmp;
    }
    packet.count = n;
    packet.points = in;
    return emit(user, &packet);
}

bool model_submit(const ModelMesh *mesh, const ModelCamera *c, const ModelProjection *points,
                  const uint8_t *map, ModelEmit emit, void *user)
{
    bool near = false;
    for (unsigned i = 0; i < mesh->point_count; ++i)
        near |= points[i].clip & NEAR_Z;
    ModelProjection face[MODEL_CLIP_LIMIT];
    for (unsigned i = 0; i < mesh->primitive_count; ++i) {
        const ModelPrimitive *p = &mesh->primitives[i];
        if (p->flags & 0x4000)
            continue;
        unsigned color = map ? map[p->color & 255] | (map[p->color >> 8] << 8) : p->color;
        if (p->flags & 2) {
            for (unsigned j = 1; j < p->count; ++j) {
                face[0] = points[p->indices[j - 1]];
                face[1] = points[p->indices[j]];
                ModelPacket edge = {i, p->cursor + 2 * j, color, 2, face, p->flags, false};
                if (!clip(c, edge, face, near, emit, user))
                    return false;
            }
        } else {
            for (unsigned j = 0; j < p->count; ++j)
                face[j] = points[p->indices[j]];
            if ((p->flags & 1) && backface(face))
                continue;
            ModelPacket polygon = {i, p->cursor, color, p->count, face, p->flags, false};
            if (!clip(c, polygon, face, near, emit, user))
                return false;
        }
    }
    return true;
}
