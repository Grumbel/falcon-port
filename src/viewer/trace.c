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

typedef struct {
    Reader *reader;
    unsigned remaining, count, subdivision;
} Comparison;

static bool compare_packet(void *user, const ModelPacket *p)
{
    Comparison *check = user;
    unsigned words = 3 + p->count * 2;
    if (check->remaining < words) {
        fprintf(stderr, "Missing or short DOS packet %u for @%04x\n", check->count, p->source);
        return false;
    }
    Reader *r = check->reader;
    unsigned source = next(r), color = next(r), n = next(r);
    if (source != p->source || color != p->color || n != p->count) {
        fprintf(stderr, "Packet %u @%04x color %04x count %u, DOS @%04x color %04x count %u\n",
                check->count, p->source, p->color, p->count, source, color, n);
        return false;
    }
    for (unsigned i = 0; i < n; ++i) {
        int x = (int16_t)next(r), y = (int16_t)next(r);
        if (p->points[i].x != x || p->points[i].y != y) {
            fprintf(stderr, "Packet %u @%04x point %u (%d,%d), DOS (%d,%d)\n", check->count, source,
                    i, p->points[i].x, p->points[i].y, x, y);
            return false;
        }
    }
    check->remaining -= words;
    ModelSpans s;
    if (!model_raster(p, check->subdivision, &s))
        return false;
    if (n > 2) {
        unsigned top = next(r), rows = next(r);
        if (top != (unsigned)s.top || rows != (unsigned)(s.bottom - s.top + 1) ||
            check->remaining < 2 + 2 * rows) {
            fprintf(stderr, "Polygon @%04x covers rows %d to %d, DOS starts at %u with %u rows\n",
                    source, s.top, s.bottom, top, rows);
            return false;
        }
        check->remaining -= 2 + 2 * rows;
        for (int y = s.top; y <= s.bottom; ++y) {
            int a = next(r), b = next(r);
            if (s.edge[y][0] != a || s.edge[y][1] != b) {
                fprintf(stderr, "Polygon @%04x row %d edges %d,%d, DOS %d,%d\n", source, y,
                        s.edge[y][0], s.edge[y][1], a, b);
                return false;
            }
        }
    }
    ++check->count;
    return !r->invalid;
}

static bool verify(const Model *m, PlayerDraw *d, const char *line, unsigned index, bool list)
{
    d->packets = !strncmp(line, "F3D2 ", 5);
    if (!d->packets && strncmp(line, "F3D1 ", 5))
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
    ModelProjection points[512];
    for (unsigned i = 0; i < n; ++i) {
        bool helper = mesh.directional && i < 4;
        ModelProjection p = model_project(c, mesh.points[i], helper);
        points[i] = p;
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
    Comparison check = {.reader = &r};
    if (d->packets) {
        for (unsigned i = 0; i < 256; ++i) {
            unsigned mr = next(&r), gb = next(&r);
            if ((mr & 0xc0) || (gb & 0xc0c0))
                return false;
            d->paint.map[i] = mr >> 8;
            d->paint.palette[3 * i] = mr;
            d->paint.palette[3 * i + 1] = gb >> 8;
            d->paint.palette[3 * i + 2] = gb;
        }
        check.subdivision = d->paint.subdivision = next(&r);
        for (unsigned i = 0; i < 8; i += 2) {
            unsigned mask = next(&r);
            d->paint.pattern[i] = mask >> 8;
            d->paint.pattern[i + 1] = mask;
        }
        check.remaining = next(&r);
        if (r.invalid || !model_submit(&mesh, c, points, d->paint.map, compare_packet, &check))
            return false;
        if (check.remaining) {
            fprintf(stderr, "%u unexpected DOS packet words\n", check.remaining);
            return false;
        }
    }
    if (r.invalid || strcmp(r.cursor, "\n"))
        return false;
    if (list) {
        printf("%5u  range %5u  L%u  pose %u  @%04x  view %u  %3u points  %3u groups", index,
               d->range, d->level, d->pose, desc, octant, n, groups);
        if (d->packets)
            printf("  %3u packets", check.count);
        putchar('\n');
    }
    return true;
}

bool trace_load(const char *path, const Model *m, PlayerDraw **draws, unsigned *count, bool list)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        return false;
    }
    char line[65536];
    size_t capacity = 0;
    bool ok = true;
    while (fgets(line, sizeof(line), f)) {
        PlayerDraw d = {0};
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
