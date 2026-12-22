/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model.h"

#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static unsigned word(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static size_t offset(const uint8_t *p)
{
    return word(p) | (size_t)word(p + 2) << 16;
}

bool model_archive(ModelArchive *a, const uint8_t *data, size_t size, bool bundle)
{
    if (size < 4)
        return false;
    if (bundle) {
        size_t bytes = word(data);
        if (!bytes || bytes > size - 4 || (size - bytes) % 2 || size - bytes > 64)
            return false;
        *a = (ModelArchive){data, size, (size - bytes - 2) / 2, true};
    } else {
        size_t table = offset(data);
        if (!table || table % 4 || table > size || size > UINT32_MAX)
            return false;
        for (size_t j = 0; j < table; j += 4) {
            size_t begin = offset(data + j);
            size_t end = j + 4 < table ? offset(data + j + 4) : size;
            if (end > size || begin >= end || end - begin < 3 ||
                word(data + begin) != end - begin - 2)
                return false;
        }
        *a = (ModelArchive){data, size, table / 4, false};
    }
    return true;
}

/* Model addresses are 16-bit. Keep intermediate arithmetic wide so even
   unaligned map records and offsets near the end cannot wrap. */
static const uint8_t *span(const Model *m, unsigned addr, size_t bytes)
{
    return addr <= m->size && bytes <= m->size - addr ? m->data + addr : NULL;
}

static unsigned pose_count(const Model *m, unsigned type, unsigned addr)
{
    const uint8_t *p = span(m, addr, 8);
    if (!p)
        return 0;
    switch (type) {
    case 0x10: // rotor / moving scenery
        return word(p + 6);
    case 0x18: { // gear table ends where the first mesh descriptor starts
        unsigned a = word(p), b = word(p + 4);
        unsigned end = a < b ? a : b;
        if (end <= addr + 8 || (end - addr) % 2)
            return 0;
        return (end - addr - 8) / 2;
    }
    case 0x2c: // variable wing sweep
        return 8;
    default:
        return 1;
    }
}

bool model_open(Model *m, const ModelArchive *a, unsigned index)
{
    if (index >= a->count)
        return false;
    unsigned header = 0;
    if (a->bundle) {
        size_t size = word(a->data);
        *m = (Model){.data = a->data + a->size - size, .size = size};
        header = word(a->data + 2 + index * 2);
    } else {
        const uint8_t *entry = a->data + offset(a->data + index * 4);
        *m = (Model){.data = entry + 2, .size = word(entry)};
    }
    const uint8_t *h = span(m, header, 1);
    if (!h)
        return false;
    unsigned start = h[0];
    if (start == 10 || start == 18) {
        if (!span(m, header, start))
            return false;
        memcpy(m->name, h + 2, 8);
        for (int i = 7; i >= 0 && (m->name[i] == ' ' || !m->name[i]); --i)
            m->name[i] = 0;
    } else if (start == 0) {
        // Extended header in OBJECTS and SOBJECTS slot 55.
        if (!span(m, header, 36))
            return false;
        start = word(h + 34);
        if (start < 36)
            return false;
    } else if (start != 1 && start != 2 && start != 9) {
        return false;
    }

    // Some lists end at the first descriptor without a sentinel (MAJOBJ 74).
    unsigned limit = m->size;
    for (unsigned j = header + start; j < limit; j += 8) {
        const uint8_t *row = span(m, j, 4);
        if (!row)
            return false;
        unsigned distance = word(row), mode = word(row + 2);
        if (mode == 0x4000 || mode == 0x8000)
            return true; // invisible / distant dot
        if (!span(m, j, 8) || m->count == COUNT(m->levels))
            return false;
        unsigned addr = word(row + 4), type = word(row + 6);
        if (type == 0x30 || type == 0x34)
            return distance == 0xffff && span(m, addr, 10); // special effects
        unsigned poses = pose_count(m, type, addr);
        if (!poses || poses > 64)
            return false;
        m->levels[m->count++] = (ModelLevel){distance, type, addr, poses, j, mode};
        if (distance == 0xffff)
            break;
        if (addr >= j + 8 && addr < limit)
            limit = addr;
    }
    return m->count != 0;
}

static ModelPoint point(const uint8_t *p)
{
    return (ModelPoint){(int16_t)word(p), (int16_t)word(p + 2), (int16_t)word(p + 4)};
}

static bool group(ModelMesh *mesh, const Model *m, unsigned addr, unsigned base, unsigned count)
{
    const uint8_t *p = span(m, addr, 4);
    if (!p)
        return false;
    unsigned flags = word(p), color = word(p + 2), cursor = addr + 4;
    bool lines = (flags & 3) == 2;
    do {
        p = span(m, cursor, 2);
        if (!p)
            return false;
        unsigned n = word(p);
        if (n == 0xffff && (flags & 0x1000))
            return true;
        if (mesh->primitive_count == COUNT(mesh->primitives))
            return false;
        ModelPrimitive *prim = &mesh->primitives[mesh->primitive_count++];
        // A polygon repeats its first vertex. A polyline has n segments.
        if (n < (lines ? 1u : 3u) || n + 1 > COUNT(prim->indices) ||
            !span(m, cursor + 2, 2 * (n + 1)))
            return false;
        *prim = (ModelPrimitive){flags, color, addr, cursor, lines ? n + 1 : n, {0}};
        for (unsigned i = 0; i <= n; ++i) {
            unsigned ref = word(p + 2 + 2 * i);
            if (ref % 16 || ref / 16 >= count)
                return false;
            prim->indices[i] = base + ref / 16;
        }
        if (!lines && prim->indices[n] != prim->indices[0])
            return false;
        cursor += 2 * (n + 2);
    } while (flags & 0x1000);
    return true;
}

static bool part(ModelMesh *mesh, const Model *m, unsigned addr, unsigned type, unsigned octant,
                 const uint8_t *component)
{
    const uint8_t *p = span(m, addr, 10);
    if (!p || (type != 0 && type != 4 && type != 8 && type != 0x1c))
        return false;
    unsigned n = word(p), base = mesh->point_count, list = word(p + 4);
    if (!base) {
        mesh->descriptor = addr;
        mesh->directional = type == 0;
    }
    unsigned vertices = word(p + 2);
    ModelPoint origin = {0};
    if (component) {
        // The turret and gun descriptors point into zero-filled rotation
        // scratch space. The component has the original, unrotated vertices.
        const uint8_t *pivot = span(m, word(component + 2), 6);
        if (!pivot || word(component + 4) != n)
            return false;
        origin = point(pivot);
        vertices = word(component + 6);
    }
    const uint8_t *v = span(m, vertices, n * 6);
    if (!v || !n || n > COUNT(mesh->points) - base)
        return false;
    for (unsigned i = 0; i < n; ++i) {
        ModelPoint u = point(v + 6 * i);
        mesh->points[mesh->point_count++] =
            (ModelPoint){u.x + origin.x, u.y + origin.y, u.z + origin.z};
    }
    if (!type) {
        const uint8_t *views = span(m, list, 16);
        if (!views)
            return false;
        list = word(views + 2 * octant);
    }
    for (;;) {
        const uint8_t *item = span(m, list, 2);
        if (!item)
            return false;
        if (word(item) == 0xffff)
            return true;
        if (mesh->group_count == COUNT(mesh->groups) || !group(mesh, m, word(item), base, n))
            return false;
        mesh->groups[mesh->group_count++] = word(item);
        list += 2;
    }
}

bool model_decode(ModelMesh *mesh, const Model *m, unsigned level, unsigned pose, unsigned octant)
{
    if (level >= m->count || pose >= m->levels[level].poses || octant >= 8)
        return false;
    const ModelLevel *lod = &m->levels[level];
    unsigned addr = lod->offset, type = lod->type;
    mesh->point_count = mesh->primitive_count = mesh->group_count = 0;
    if (type == 0x0c) {
        // Hull, turret and gun in their rest positions.
        const uint8_t *parts = span(m, addr, 3 * 14);
        if (!parts)
            return false;
        for (unsigned i = 0; i < 3; ++i) {
            const uint8_t *p = parts + 14 * i;
            if (!part(mesh, m, word(p + 10), word(p + 12), octant, p))
                return false;
        }
    } else if (type == 0x10 || type == 0x18 || type == 0x2c) {
        // Rotor tables have a separate destination before source zero.
        unsigned table = type == 0x10 ? 10 : 8;
        const uint8_t *p = span(m, addr, table + 2 * lod->poses);
        if (!p)
            return false;
        // Gear position zero dispatches the clean airframe without a patch.
        if (type == 0x18 && pose == 0)
            return part(mesh, m, word(p), word(p + 2), octant, NULL);
        unsigned desc = word(p + (type == 0x18 ? 4 : 0));
        if (!part(mesh, m, desc, word(p + 2), octant, NULL))
            return false;
        // Apply the vertex patch locally. Several LODs can share this array.
        unsigned n = word(p + (type == 0x18 ? 6 : 4));
        unsigned dst = word(p + (type == 0x2c ? 6 : 8));
        unsigned src = word(p + table + pose * 2);
        unsigned vertices = word(m->data + desc + 2);
        const uint8_t *v = span(m, src, n * 6);
        if (!v || dst < vertices || (dst - vertices) % 6 ||
            (dst - vertices) / 6 + n > mesh->point_count)
            return false;
        for (unsigned i = 0; i < n; ++i)
            mesh->points[(dst - vertices) / 6 + i] = point(v + i * 6);
    } else if (!part(mesh, m, addr, type, octant, NULL)) {
        return false;
    }
    return true;
}
