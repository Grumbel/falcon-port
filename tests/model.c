/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "model_view.h"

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

int main(void)
{
    test_camera();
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
