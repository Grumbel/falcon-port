/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model_raster.h"

#include <assert.h>
#include <stdio.h>

static void save(const char *file, const uint8_t *bytes, size_t size)
{
    FILE *f = fopen(file, "wbx");
    assert(f && fwrite(bytes, 1, size, f) == size);
    assert(!fclose(f));
}

static void put(uint8_t *p, unsigned value)
{
    p[0] = value;
    p[1] = value >> 8;
}

static void test_camera(void)
{
    Model m = {.count = 3,
               .levels = {{.distance = 120, .mode = 0x1000}, {.distance = 240}, {.distance = 780}}};
    assert(model_level(&m, 120, 1) == 0);
    assert(model_level(&m, 121, 1) == 1);
    assert(model_level(&m, 0, 2) == 1);
    assert(model_level(&m, 780, 0) == 2);
    assert(model_level(&m, 781, 0) == m.count);

    ModelCamera c = {.basis = {{16384, 0, 0}, {0, 16384, 0}, {0, 0, 16384}},
                     .focal = 318,
                     .cx = 160,
                     .cy = 85,
                     .bottom = 169};
    ModelPoint helpers[] = {{0, 0, 122}, {-200, 0, 0}, {0, 0, 200}, {0, 200, 0}};
    for (unsigned i = 0; i < 8; ++i) {
        c.translation[0] = (i & 1) ? 1 : 0;
        c.translation[1] = (i & 4) ? -1 : 0;
        c.translation[2] = (i & 2) ? -62 : -61;
        assert(model_octant(&c, helpers) == i);
    }
    c.translation[0] = c.translation[1] = 0;
    c.translation[2] = 200;
    ModelProjection p = model_project(&c, (ModelPoint){-3, 3, 0}, false);
    assert(p.xyz[0] == -2 && p.xyz[1] == 1 && p.xyz[2] == 200);
    assert(!p.clip && p.x == 157 && p.y == 86);
    assert(model_project(&c, (ModelPoint){0, 0, -398}, false).clip == 1);
    assert(model_project(&c, (ModelPoint){-202, 202, 0}, false).clip == 18);
    assert(model_project(&c, (ModelPoint){202, -202, 0}, false).clip == 12);
    assert(model_project(&c, (ModelPoint){0, -200, 0}, false).clip == 32);
    assert(model_project(&c, (ModelPoint){0, 200, 0}, false).clip == 64);
}

typedef struct {
    unsigned count;
    ModelProjection points[MODEL_CLIP_LIMIT];
} Result;

static bool collect(void *user, const ModelPacket *p)
{
    Result *r = user;
    assert(!r->count && p->count <= MODEL_CLIP_LIMIT);
    r->count = p->count;
    for (unsigned i = 0; i < p->count; ++i)
        r->points[i] = p->points[i];
    return true;
}

static Result submit(ModelCamera *c, ModelPoint a, ModelPoint b, ModelPoint d, unsigned flags)
{
    ModelMesh mesh = {.point_count = 3, .primitive_count = 1};
    mesh.primitives[0] =
        (ModelPrimitive){.flags = flags, .count = flags & 2 ? 2 : 3, .indices = {0, 1, 2}};
    ModelProjection points[] = {model_project(c, a, false), model_project(c, b, false),
                                model_project(c, d, false)};
    Result result = {0};
    assert(model_submit(&mesh, c, points, NULL, collect, &result));
    return result;
}

static void test_clipping(void)
{
    ModelCamera c = {.basis = {{16384, 0, 0}, {0, 16384, 0}, {0, 0, 16384}},
                     .focal = 200,
                     .cx = 100,
                     .cy = 50,
                     .bottom = 99};
    ModelPoint a = {-80, -80, 400}, b = {80, -80, 400}, d = {0, 80, 400};
    assert(submit(&c, a, b, d, 1).count == 3);
    assert(!submit(&c, b, a, d, 1).count);
    assert(submit(&c, b, a, d, 0).count == 3);
    assert(!submit(&c, a, b, d, 0x4000).count);
    assert(submit(&c, a, a, a, 1).count == 3); // zero dot survives

    // Screen clipping starts at the outside vertex and truncates the
    // displacement. The first output is the second point of edge 0.
    d.y = 200;
    Result r = submit(&c, a, b, d, 0);
    assert(r.count == 4 && r.points[0].x == 140 && r.points[0].y == 10);
    assert(r.points[1].x == 114 && r.points[1].y == 99);
    assert(r.points[2].x == 86 && r.points[2].y == 99);
    assert(r.points[3].x == 60 && r.points[3].y == 10);
    // Line clipping instead starts at the strip's first point.
    r = submit(&c, b, d, a, 2);
    assert(r.count == 2 && r.points[1].x == 115 && r.points[1].y == 99);
    assert(!submit(&c, d, d, d, 0).count);

    a = (ModelPoint){-300, 0, 400};
    b = (ModelPoint){300, 0, 400};
    r = submit(&c, a, b, d, 2);
    assert(r.count == 2 && r.points[0].x == 0 && r.points[1].x == 200);
    a = (ModelPoint){0, -300, 400};
    b = (ModelPoint){0, 300, 400};
    r = submit(&c, a, b, d, 2);
    assert(r.count == 2 && r.points[0].y == 0 && r.points[1].y == 99);
    a = (ModelPoint){0, 0, 0};
    b = (ModelPoint){40, 0, 400};
    r = submit(&c, b, a, d, 2);
    assert(r.count == 2 && r.points[0].x == 100 && r.points[1].x == 120);
    r = submit(&c, a, b, (ModelPoint){-40, 0, 400}, 0);
    assert(r.count == 4 && r.points[0].xyz[2] == 2 && r.points[3].xyz[2] == 2);
}

static void test_raster(void)
{
    ModelProjection points[] = {
        {.x = 12, .y = 30}, {.x = 22, .y = 30}, {.x = 7, .y = 30}, {.x = 10, .y = 30}};
    ModelPacket p = {.points = points, .count = 4};
    ModelSpans s;
    assert(model_raster(&p, 0, &s));
    assert(s.top == 30 && s.bottom == 30 && s.edge[30][0] == 7 && s.edge[30][1] == 22);

    points[2].x = 22;
    points[3].x = 12;
    points[2].y = points[3].y = 40;
    p.flags = 0x400;
    assert(model_raster(&p, 2, &s));
    assert(s.top == 30 && s.bottom == 39 && s.edge[30][0] < 22 && s.edge[30][1] > 12);
    p.clipped = true;
    assert(model_raster(&p, 2, &s));
    assert(s.edge[30][0] == 22 && s.edge[30][1] == 12);

    p.count = 2;
    points[1].y = 35;
    assert(model_raster(&p, 0, &s));
    assert(s.top == 30 && s.bottom == 35 && s.edge[30][0] == 12 && s.edge[30][1] == 12);
    assert(s.edge[35][0] == 21 && s.edge[35][1] == 22);
    points[1] = points[0];
    assert(model_raster(&p, 0, &s));
    assert(s.top == 30 && s.bottom == 30 && s.edge[30][0] == 12 && s.edge[30][1] == 12);
    points[0].y = MODEL_ROWS;
    assert(!model_raster(&p, 0, &s));
}

int main(void)
{
    test_camera();
    test_clipping();
    test_raster();
    // One unaligned map record with a two-pose triangle and a line strip.
    // The last octant selects only the line.
    enum {
        anim = 9,
        desc = 23,
        vertices = 33,
        alternate = 51,
        views = 57,
        list = 73,
        face = 79,
        line = 95,
        clean = 107,
        length = 117
    };
    uint8_t bytes[6 + length] = {4, 0, 0, 0, length, 0, 1};
    uint8_t *d = bytes + 6;
    put(d + 1, 0xffff);
    put(d + 5, anim);
    put(d + 7, 0x10);
    put(d + anim, desc);
    put(d + anim + 4, 1);
    put(d + anim + 6, 2);
    put(d + anim + 8, vertices);
    put(d + anim + 10, alternate);
    put(d + anim + 12, vertices);
    put(d + desc, 3);
    put(d + desc + 2, vertices);
    put(d + desc + 4, views);
    put(d + vertices, -100);
    put(d + vertices + 4, -100);
    put(d + vertices + 6, 100);
    put(d + vertices + 10, -100);
    put(d + vertices + 16, 100);
    put(d + alternate, -50);
    for (unsigned i = 0; i < 8; ++i)
        put(d + views + i * 2, i == 7 ? list + 2 : list);
    put(d + list, face);
    put(d + list + 2, line);
    put(d + list + 4, 0xffff);
    put(d + face, 0x1001);
    put(d + face + 2, 19);
    put(d + face + 4, 3);
    put(d + face + 8, 16);
    put(d + face + 10, 32);
    put(d + face + 14, 0xffff);
    put(d + line, 2);
    put(d + line + 2, 20);
    put(d + line + 4, 2);
    put(d + line + 8, 16);
    put(d + line + 10, 32);

    ModelArchive a;
    Model m;
    ModelMesh mesh;
    for (size_t i = 0; i < sizeof(bytes); ++i)
        assert(!model_archive(&a, bytes, i, false));
    assert(model_archive(&a, bytes, sizeof(bytes), false) && a.count == 1);
    assert(!model_open(&m, &a, 1));
    assert(model_open(&m, &a, 0) && m.count == 1 && m.levels[0].poses == 2);
    assert(model_decode(&mesh, &m, 0, 1, 0) && mesh.points[0].x == -100);
    assert(model_decode(&mesh, &m, 0, 0, 0) && mesh.points[0].x == -50);
    assert(mesh.point_count == 3 && mesh.primitive_count == 2);
    assert(mesh.primitives[0].count == 3 && mesh.primitives[0].color == 19);
    assert(mesh.primitives[1].count == 3 && mesh.primitives[1].indices[2] == 2);
    assert(model_decode(&mesh, &m, 0, 0, 7) && mesh.primitive_count == 1);
    assert(!model_decode(&mesh, &m, 0, 2, 0));
    assert(!model_decode(&mesh, &m, 1, 0, 0));
    assert(!model_decode(&mesh, &m, 0, 0, 8));

    uint8_t graph[0x4f3 + 768] = {[0x4f3 + 3 * 19] = 63, [0x4f3 + 3 * 20 + 1] = 63};
    save("VGRAPH", graph, sizeof(graph));
    save("OBJECTS", bytes, sizeof(bytes));

    // Two bundle headers sharing the same payload.
    put(bytes, length);
    put(bytes + 2, 0);
    put(bytes + 4, 0);
    assert(model_archive(&a, bytes, sizeof(bytes), true) && a.count == 2);
    assert(model_open(&m, &a, 1) && model_decode(&mesh, &m, 0, 0, 0));
    // A single-list mesh seen through a half-scale camera from Z = 200.
    put(d + 5, desc);
    put(d + 7, 4);
    put(d + desc + 4, list);
    save("FALCOBJ.BIN", bytes, sizeof(bytes));
    const uint8_t trace[] =
        "F3D1 0032 0000 0000 0001 0017 0000 013e 00a0 0064 0000 00c7"
        " 4000 0000 0000 0000 0000 4000 0000 4000 0000 0000 0000 00c8 0003"
        " ffceffce00c8000000510015 0032ffce00c8000000ef0015 0000003200c8000000a000b3"
        " 0002 004f 005f\n";
    save("player.trace", trace, sizeof(trace) - 1);
    // Map color 19 to a blue DAC entry, and 0 to a nonzero high byte.
    // The two edges of the line strip have separate payload cursors.
    FILE *f = fopen("packets.trace", "wx");
    assert(f);
    fprintf(f, "F3D2 %.*s", (int)sizeof(trace) - 7, trace + 5);
    for (unsigned i = 0; i < 256; ++i)
        fprintf(f, " %02x0000%02x", i == 19 ? 21 : i == 0 ? 1 : i, i == 21 ? 63 : 0);
    fputs(" 0000 55aa55aa55aa55aa 0155"
          "0053011500030051001500ef001500a000b3"
          "0015009e",
          f);
    // Opposite edges step by half a pixel per row. DOS excludes the bottom row.
    for (unsigned y = 0; y < 158; ++y)
        fprintf(f, "%04x%04x", 239 - (y + 1) / 2, 81 + y / 2);
    fputs("0065011400020051001500ef0015"
          "00670114000200ef001500a000b3\n",
          f);
    assert(!fclose(f));
    put(d + desc + 4, views);
    put(d + 5, anim);

    // A landing gear wrapper has the detailed descriptor at +4 and the
    // vertex patch count at +6. The pointer table ends at the descriptor.
    put(d + 7, 0x18);
    put(d + clean, 3);
    put(d + clean + 2, vertices);
    put(d + clean + 4, views);
    put(d + anim, clean);
    put(d + anim + 4, desc);
    put(d + anim + 6, 1);
    assert(model_open(&m, &a, 0) && m.levels[0].poses == 3);
    put(d + desc, 0); // Retracted gear never reads the extended mesh.
    assert(model_decode(&mesh, &m, 0, 0, 0) && mesh.points[0].x == -100);
    assert(!model_decode(&mesh, &m, 0, 1, 0));
    put(d + desc, 3);
    assert(model_decode(&mesh, &m, 0, 1, 0) && mesh.points[0].x == -50);

    // Check an articulated vehicle using the same triangle for all parts.
    // The descriptor points into scratch space, so only the component
    // source coordinates plus its origin give the correct position.
    uint8_t vehicle[200] = {0};
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t *part = vehicle + 14 * i;
        put(part + 2, 42);
        put(part + 4, 3);
        put(part + 6, 48 + vertices);
        put(part + 10, 48 + desc);
        put(part + 12, 4);
    }
    put(vehicle + 42, 70);
    for (unsigned i = 0; i < length; ++i)
        vehicle[48 + i] = d[i];
    put(vehicle + 48 + desc + 2, 160);
    put(vehicle + 48 + desc + 4, 48 + list);
    put(vehicle + 48 + list, 48 + face);
    put(vehicle + 48 + list + 2, 0xffff);
    Model tank = {
        .data = vehicle, .size = sizeof(vehicle), .count = 1, .levels = {{100, 0x0c, 0, 1}}};
    assert(model_decode(&mesh, &tank, 0, 0, 0) && mesh.point_count == 9);
    assert(mesh.points[6].x == -30 && mesh.primitives[2].indices[1] == 7);

    put(d + face + 8, 17); // unaligned index
    assert(!model_decode(&mesh, &m, 0, 0, 0));
    put(d + face + 8, 48); // past vertex table
    assert(!model_decode(&mesh, &m, 0, 0, 0));
    put(d + face + 8, 16);
    put(d + face + 12, 16); // open polygon
    assert(!model_decode(&mesh, &m, 0, 0, 0));
    put(d + face + 12, 0);
    put(d + anim + 10, 0xffff); // truncated pose
    assert(!model_decode(&mesh, &m, 0, 1, 0));
    put(d + list, length - 1);
    assert(!model_decode(&mesh, &m, 0, 0, 0));
    return 0;
}
