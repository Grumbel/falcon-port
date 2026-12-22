/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model_view.h"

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

ModelProjection model_project(const ModelCamera *c, ModelPoint point, bool helper)
{
    ModelProjection p = {0};
    for (int i = 0; i < 3; ++i)
        p.xyz[i] = rotate(c, point, i) + (helper ? 0 : c->translation[i]);
    if (helper)
        return p;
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
