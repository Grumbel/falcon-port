/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *cursor;
    bool invalid;
} Reader;

// Each value occupies exactly four hex digits, even within an XYZ tuple.
static unsigned next(Reader *r)
{
    while (*r->cursor == ' ')
        ++r->cursor;
    unsigned v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = *r->cursor;
        if (c >= '0' && c <= '9')
            v = v * 16 + c - '0';
        else if (c >= 'a' && c <= 'f')
            v = v * 16 + c - 'a' + 10;
        else {
            r->invalid = true;
            return 0;
        }
        ++r->cursor;
    }
    return v;
}

static bool verify(const Model *m, PlayerDraw *d, const char *line, unsigned index, bool list)
{
    if (strncmp(line, "F3D1 ", 5))
        return false;
    Reader r = {line + 5, false};
    d->range = next(&r);
    int detail = (int16_t)next(&r);
    unsigned gear = next(&r);
    unsigned row = next(&r);
    unsigned desc = next(&r);
    unsigned octant = next(&r);
    ModelCamera *c = &d->camera;
    c->focal = next(&r);
    c->cx = next(&r);
    c->cy = next(&r);
    c->top = next(&r);
    c->bottom = next(&r);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            c->basis[i][j] = next(&r);
    for (int i = 0; i < 3; ++i)
        c->translation[i] = next(&r);
    unsigned n = next(&r);
    if (r.invalid || !c->focal || c->bottom < c->top || !c->cx || octant >= 8)
        return false;
    d->level = model_level(m, d->range, detail);
    if (d->level == m->count || m->levels[d->level].row != row) {
        fprintf(stderr, "Range %u selected level %u, DOS row @%04x\n", d->range, d->level, row);
        return false;
    }
    d->pose = m->levels[d->level].type == 0x18 ? gear : 0;
    ModelMesh mesh;
    if (!model_decode(&mesh, m, d->level, d->pose, octant) || mesh.descriptor != desc ||
        mesh.point_count != n || (mesh.directional && n < 4)) {
        fprintf(stderr, "Mesh mismatch for DOS descriptor @%04x, pose %u\n", desc, d->pose);
        return false;
    }
    d->octant = mesh.directional ? model_octant(c, mesh.points) : 0;
    if (d->octant != octant) {
        fprintf(stderr, "View %u, DOS selected %u\n", d->octant, octant);
        return false;
    }
    for (unsigned i = 0; i < n; ++i) {
        bool helper = mesh.directional && i < 4;
        ModelProjection p = model_project(c, mesh.points[i], helper);
        uint16_t values[] = {p.xyz[0], p.xyz[1], p.xyz[2], p.clip, p.x, p.y};
        unsigned fields = helper ? 3 : (p.clip & 31) ? 4 : 6;
        for (unsigned j = 0; j < fields; ++j) {
            unsigned actual = next(&r);
            if (r.invalid || values[j] != actual) {
                static const char *names[] = {"X", "Y", "Z", "clip", "screen X", "screen Y"};
                fprintf(stderr, "Vertex %u %s is %04x, expected %04x from DOS\n", i, names[j],
                        values[j], actual);
                return false;
            }
        }
    }
    unsigned groups = next(&r);
    if (groups != mesh.group_count) {
        fprintf(stderr, "Decoded %u groups, DOS visited %u\n", mesh.group_count, groups);
        return false;
    }
    for (unsigned i = 0; i < groups; ++i) {
        unsigned actual = next(&r);
        if (mesh.groups[i] != actual) {
            fprintf(stderr, "Group %u is @%04x, expected @%04x from DOS\n", i, mesh.groups[i],
                    actual);
            return false;
        }
    }
    if (r.invalid || strcmp(r.cursor, "\n"))
        return false;
    if (list)
        printf("%5u  range %5u  L%u  pose %u  @%04x  view %u  %3u points  %3u groups\n", index,
               d->range, d->level, d->pose, desc, octant, n, groups);
    return true;
}

bool trace_load(const char *path, const Model *m, PlayerDraw **draws, unsigned *count, bool list)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        return false;
    }
    char line[16384];
    size_t capacity = 0;
    bool ok = true;
    while (fgets(line, sizeof(line), f)) {
        PlayerDraw d;
        if (!verify(m, &d, line, *count, list)) {
            fprintf(stderr, "%s: invalid or mismatched draw %u\n", path, *count);
            ok = false;
            break;
        }
        if (!list) {
            if (*count == capacity) {
                size_t size = capacity ? capacity * 2 : 128;
                PlayerDraw *p = size > capacity && size <= SIZE_MAX / sizeof(d)
                                    ? realloc(*draws, size * sizeof(d))
                                    : NULL;
                if (!p) {
                    ok = false;
                    break;
                }
                *draws = p;
                capacity = size;
            }
            (*draws)[*count] = d;
        }
        ++*count;
    }
    if (ok && !*count)
        fprintf(stderr, "%s: no player draws, try an external view\n", path);
    ok = ok && !ferror(f) && *count;
    fclose(f);
    if (ok)
        fprintf(stderr, "Verified %u F-16 draws\n", *count);
    return ok;
}
