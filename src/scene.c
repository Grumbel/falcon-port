/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "scene.h"
#include "dos.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* FALCONCD.EXE at the host's fixed load address, see docs/renderer.md. */
enum {
    CODE = 0x177c0,
    WORK = 0x731e0,
    POINTS = 0x441e, // Transformed mesh points, 16 bytes each
    WORLD = 0x3820,  // World to camera rotation, Q15
    MODEL = 0x3838,  // Object to world rotation
    OBJECT = 0x3850, // Object to camera rotation and translation
    GROUND = 0x9ca0, // Code of the height field
    GROUND_DATA = 0x69d1,
    GRID = 0xccd, // World units between the finest points
    // The map of 512x512 points and the part of it in memory
    MAP_GRID = 4 * GRID,
    MAP_ORIGIN = 256 * MAP_GRID, // World coordinate of its first point, negated
    MAP_SIZE = 512,
    MAP_TILES = 0x1f40, // 5x5 regions of 16x16 heights
    MAP_COLORS = 0x4040,
    MAP_NONE = 0x60, // No hills from here on
    DISTANT = 32,    // Range in points, always in memory
};

static uint16_t reg(uc_engine *cpu, int id)
{
    uint16_t value = 0;
    uc_reg_read(cpu, id, &value);
    return value;
}

static int sword(const uint8_t *p)
{
    return (int16_t)word(p);
}

void scene_init(SceneCapture *s, uint8_t *vga_tag)
{
    memset(s, 0, sizeof *s);
    s->vga_tag = vga_tag;
    s->widen_x = s->widen_y = 1;
}

static bool supported(const uint8_t *m)
{
    static const struct {
        unsigned addr;
        uint8_t code[6];
    } known[] = {
        {0x069b, {0x1e, 0x06, 0xb8, 0x1e, 0x73, 0x8e}},
        {0x1066, {0xe8, 0x40, 0xf0, 0x8b, 0x1e, 0x88}},
        {0x9790, {0xad, 0x8b, 0xc8, 0xb8, 0x1e, 0x5d}},
        {0xa0ce, {0xad, 0x8b, 0xc8, 0x2e, 0x80, 0x3e}},
        {0xa257, {0x8b, 0xd9, 0xbf, 0x60, 0x63, 0x2e}},
        {0x1d26, {0x1e, 0x06, 0x8c, 0xd8, 0x8e, 0xc0}},
        {0x1d6e, {0x1e, 0x06, 0x8c, 0xd8, 0x8e, 0xc0}},
        {0x91b4, {0x1e, 0x06, 0x2e, 0x8b, 0x0e, 0x26}},
        {0x1f01, {0x06, 0xb8, 0x1e, 0x73, 0x8e, 0xc0}},
        {0x7389, {0x1e, 0x06, 0x2e, 0x8c, 0x06, 0x52}},
        {0x7618, {0x1e, 0x06, 0x2e, 0x8c, 0x06, 0x52}},
        {0x8826, {0x2e, 0xa2, 0x6a, 0x00, 0x06, 0xb8}},
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i)
        if (memcmp(m + CODE + known[i].addr, known[i].code, sizeof known[i].code))
            return false;
    // Reads the first column of the grid from the code of the height field
    static const uint8_t grid[] = {0x2e, 0x8b, 0x2e, 0xa4, 0x00, 0x8b, 0xc6, 0x2b, 0xc5};
    // Starts to draw the hills, looks up a height
    static const uint8_t hills[] = {0x2e, 0xf6, 0x06, 0xc9, 0x00, 0x04, 0x75, 0x01, 0xc3};
    static const uint8_t height[] = {0x2e, 0xc6, 0x06, 0xdd, 0x00, 0x00, 0x2e, 0x8b, 0x1e};
    return !memcmp(m + GROUND + 0x4325, grid, sizeof grid) &&
           !memcmp(m + GROUND + 0x38e0, hills, sizeof hills) &&
           !memcmp(m + GROUND + 0x1387, height, sizeof height);
}

static void set_tag(SceneCapture *s, uint8_t tag)
{
    s->tag = *s->vga_tag = tag;
}

uint8_t scene_next(const SceneCapture *s)
{
    uint8_t id = s->history[s->current].id;
    if (id && !s->flipped)
        return id;
    return id + 1 == SCENE_HUD ? 1 : id + 1;
}

static Scene *next_scene(SceneCapture *s)
{
    uint8_t id = scene_next(s);
    s->current = (s->current + 1) % SCENE_HISTORY;
    Scene *scene = &s->history[s->current];
    scene->id = id;
    scene->point_count = scene->command_count = scene->view_count = 0;
    scene->sprite_count = scene->texel_count = 0;
    s->flipped = false;
    return scene;
}

static int32_t dword(const uint8_t *p)
{
    return (int32_t)(word(p) | (uint32_t)word(p + 2) << 16);
}

static SceneView read_view(const SceneCapture *s, const uint8_t *m)
{
    const uint8_t *code = m + CODE, *matrix = m + WORK + WORLD;
    SceneView v = {.left = sword(code + 0x0c),
                   .top = sword(code + 0x0e),
                   .right = sword(code + 0x10),
                   .bottom = sword(code + 0x12),
                   .cx = sword(code + 0x14),
                   .cy = sword(code + 0x16),
                   .focal = sword(code + 0x1a) - 2};
    const float widen[3] = {s->widen_x, s->widen_y, 1};
    for (int i = 0; i < 9; ++i)
        v.camera[i / 3][i % 3] = sword(matrix + 2 * i) / 32767.f * widen[i % 3];
    unsigned position = addr(word(code + 0x5c), word(code + 0x5e));
    if (position <= RAM - 12) {
        v.north = dword(m + position);
        v.east = dword(m + position + 4);
        v.up = dword(m + position + 8);
    }
    return v;
}

/* Returns null when the scene is full. The guest pixels remain untagged
   and stay visible. */
static SceneCommand *command(const SceneCapture *s, Scene *scene, const uint8_t *m, unsigned kind,
                             unsigned count)
{
    SceneView view = read_view(s, m);
    unsigned n = scene->view_count;
    if (!n || memcmp(&scene->views[n - 1], &view, sizeof view)) {
        if (n == SCENE_VIEWS)
            return NULL;
        scene->views[scene->view_count++] = view;
    }
    if (scene->command_count == SCENE_COMMANDS || scene->point_count + count > SCENE_POINTS)
        return NULL;
    SceneCommand *c = &scene->commands[scene->command_count++];
    *c = (SceneCommand){.kind = kind,
                        .view = scene->view_count - 1,
                        .color = m[CODE + 0x6a],
                        .coverage = 64,
                        .first = scene->point_count,
                        .count = count};
    scene->point_count += count;
    return c;
}

/* Remember the position of an object or terrain tile. Both start with
   32-bit coordinates north, east and up. */
static void place(SceneCapture *s, uc_engine *cpu, const uint8_t *m, bool terrain)
{
    unsigned instance = addr(reg(cpu, UC_X86_REG_DS), reg(cpu, UC_X86_REG_DI));
    unsigned camera = terrain ? addr(reg(cpu, UC_X86_REG_ES), reg(cpu, UC_X86_REG_BX))
                              : addr(word(m + CODE + 0x5c), word(m + CODE + 0x5e));
    s->object.valid = instance <= RAM - 48 && camera <= RAM - 12;
    if (!s->object.valid)
        return;
    int32_t delta[3];
    for (int i = 0; i < 3; ++i) {
        const uint8_t *a = m + instance + 4 * i, *b = m + camera + 4 * i;
        delta[i] = (int32_t)((uint32_t)dword(a) - (uint32_t)dword(b));
    }
    s->object = (SceneObject){
        true, terrain, reg(cpu, UC_X86_REG_DS), instance, {delta[1], -(float)delta[2], delta[0]}};
}

/* World units per model unit, before the guest normalizes the range */
static float scale(const SceneObject *o, const uint8_t *m)
{
    int size = sword(m + o->address + 0x20);
    unsigned shift = word(m + CODE + 0x26) & 15;
    if (o->terrain)
        return (float)((unsigned)(uint16_t)size << shift & 0xffff);
    if (word(m + o->address + 0x24) & 0x80)
        size = 16;
    return (size > 0 ? 16.f / size : -size / 16.f) * (1 << shift);
}

/* The guest rounds to whole units, which is visible at higher
   resolutions. Repeat the calculation from the source vertex, and use
   the result if it lies in the same direction. */
static ScenePoint point(const SceneCapture *s, const SceneView *view, const uint8_t *m,
                        unsigned ref)
{
    const uint8_t *p = m + WORK + POINTS + ref;
    const SceneObject *o = &s->object;
    const float guest[3] = {sword(p) * s->widen_x, sword(p + 2) * s->widen_y, sword(p + 4)};
    float unit = 1; // World units per guest unit
    if (o->valid) {
        unsigned segment = o->terrain ? o->segment : word(m + CODE + 0x52);
        unsigned mesh = addr(segment, word(m + CODE + 0x56));
        const uint8_t *vertex = m + addr(segment, (uint16_t)(word(m + mesh + 2) + ref / 16 * 6));
        const uint8_t *model = m + WORK + MODEL;
        bool fixed = o->terrain || m[CODE + 0x7d];
        float size = scale(o, m), world[3], camera[3], along = 0, square = 0;
        for (int i = 0; i < 3; ++i) {
            world[i] = o->offset[i];
            for (int j = 0; j < 3; ++j)
                world[i] += sword(vertex + 2 * j) * size *
                            (fixed ? i == j : sword(model + 6 * j + 2 * i) / 32767.f);
        }
        for (int i = 0; i < 3; ++i) {
            camera[i] = 0;
            for (int j = 0; j < 3; ++j)
                camera[i] += world[j] * view->camera[j][i];
            along += guest[i] * camera[i];
            square += camera[i] * camera[i];
        }
        float ratio = along / fmaxf(square, 1e-6f), length = ratio * sqrtf(square);
        // Rounding of the object's position grows with the size of the model.
        float slack = 4 + (o->terrain ? 0 : abs(sword(m + o->address + 0x20)) / 8.f);
        bool same = ratio > 0;
        const float widen[3] = {s->widen_x, s->widen_y, 1};
        for (int i = 0; i < 3; ++i)
            same &= fabsf(guest[i] - ratio * camera[i]) <= slack * widen[i] + length / 64 ||
                    abs(sword(p + 2 * i)) > 32000;
        if (same)
            return (ScenePoint){world[0], world[1], world[2]};
        if (!o->terrain)
            unit = size * 32767 / fmaxf(1, word(m + CODE + 0x3660));
    }
    // Back through the inverse rotation
    float world[3] = {0};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            world[i] += view->camera[i][j] * guest[j] * unit;
    return (ScenePoint){world[0], world[1], world[2]};
}

/* The ground is a grid of 8x8 points at three levels of detail. The
   guest adds rounded steps in camera space. Start from the position in
   the grid and the height instead. Returns false for other data. */
static bool ground_point(const SceneCapture *s, const SceneView *view, const uint8_t *m,
                         unsigned base, unsigned ref, ScenePoint *out)
{
    // Offsets of variables and immediate operands in GROUND
    static const struct {
        uint16_t points, shift, heights, column, east, row, north;
    } levels[] = {{0x1c65, 0, 0x46e9, 0xa4, 0x4331, 0xa2, 0x43df},
                  {0x1465, 2, 0x4769, 0xa8, 0x436a, 0xa6, 0x4418},
                  {0x0c65, 4, 0x47a9, 0xac, 0x43a3, 0xaa, 0x4451}};
    // World directions along a row and from one row to the next, by heading
    static const int8_t steps[4][4] = {{1, 0, 0, -1}, {0, -1, -1, 0}, {-1, 0, 0, 1}, {0, 1, 1, 0}};
    const uint8_t *code = m + GROUND, *data = m + addr(GROUND_DATA, 0);
    unsigned level = 0;
    while (level < 3 && levels[level].points != base)
        ++level;
    if (level == 3 || ref >= 64 * 16 || ref % 16)
        return false;
    unsigned index = ref / 16, shift = levels[level].shift;
    const int8_t *step = steps[word(code + 0xf4) >> 12 & 3];
    int along = index % 8, across = index / 8, unit = 1 << shift;
    int east = (sword(code + 0x4323) - sword(code + levels[level].column)) * GRID -
               word(code + levels[level].east) + (along * step[0] + across * step[2]) * GRID;
    int north = (sword(code + 0x43d1) + sword(code + levels[level].row)) * GRID -
                word(code + levels[level].north) + (along * step[1] + across * step[3]) * GRID;
    int height = data[levels[level].heights + index] << 8;
    if (!level)
        height |= data[levels[level].heights + 64 + index];
    int32_t above = word(code + 0x158) | (uint32_t)word(code + 0x15a) << 16;
    const float world[3] = {(float)east * unit, (float)above - height, (float)north * unit};

    // The guest's point is scaled to keep the distance in 16 bits.
    float guest_unit = 1 << (shift + (word(code + 0x164) & 15)), guest[3];
    const float widen[3] = {s->widen_x, s->widen_y, 1};
    bool same = true;
    for (int i = 0; i < 3; ++i) {
        float camera = 0;
        guest[i] = sword(data + base + ref + 2 * i) * widen[i] * guest_unit;
        for (int j = 0; j < 3; ++j)
            camera += world[j] * view->camera[j][i];
        same &= fabsf(guest[i] - camera) <= 16 * widen[i] * guest_unit + fabsf(camera) / 64;
    }
    *out = (ScenePoint){world[0], world[1], world[2]};
    if (!same) {
        float turned[3] = {0};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                turned[i] += view->camera[i][j] * guest[j];
        *out = (ScenePoint){turned[0], turned[1], turned[2]};
    }
    return true;
}

static Scene *current_scene(SceneCapture *s)
{
    Scene *scene = &s->history[s->current];
    return s->flipped || !scene->id ? next_scene(s) : scene;
}

/* Decode a bitmap of one byte or two packed pixels per byte. */
static bool texels(Scene *scene, SceneSprite *sprite, const uint8_t *m, unsigned segment,
                   unsigned mesh, bool packed)
{
    sprite->source = addr(segment, mesh);
    for (unsigned i = 0; i < scene->sprite_count; ++i)
        if (scene->sprites[i].source == sprite->source) {
            sprite->texels = scene->sprites[i].texels;
            return true;
        }
    unsigned count = sprite->width * sprite->height;
    if (!count || count > SCENE_TEXELS - scene->texel_count)
        return false;
    const uint8_t *colors = m + addr(segment, (uint16_t)(mesh + 14));
    unsigned data = packed ? word(m + addr(segment, (uint16_t)(mesh + 30))) : mesh + 14;
    uint8_t *out = scene->texels + scene->texel_count;
    for (unsigned i = 0; i < count; ++i) {
        uint8_t byte = m[addr(segment, (uint16_t)(data + (packed ? i / 2 : i)))];
        out[i] = !packed ? byte : colors[i % 2 ? byte & 15 : byte >> 4];
    }
    sprite->texels = scene->texel_count;
    scene->texel_count += count;
    return true;
}

/* A place in the scene for a bitmap at the position of the object that
   the guest is about to draw */
static SceneSprite *next_sprite(SceneCapture *s, uc_engine *cpu, Scene *scene)
{
    unsigned instance = addr(reg(cpu, UC_X86_REG_DS), reg(cpu, UC_X86_REG_DI));
    if (!s->object.valid || instance != s->object.address || scene->sprite_count == SCENE_SPRITES)
        return NULL;
    const float *offset = s->object.offset;
    SceneSprite *out = &scene->sprites[scene->sprite_count];
    *out = (SceneSprite){.center = {offset[0], offset[1], offset[2]}, .size = {INFINITY, INFINITY}};
    return out;
}

/* Distant objects are a single pixel with the color in SI. */
static void dot(SceneCapture *s, uc_engine *cpu, const uint8_t *m)
{
    s->captured = false;
    Scene *scene = current_scene(s);
    SceneSprite *out = next_sprite(s, cpu, scene);
    if (!out || scene->texel_count == SCENE_TEXELS)
        return;
    SceneCommand *c = command(s, scene, m, SCENE_SPRITE, 0);
    if (!c)
        return;
    uint8_t color = reg(cpu, UC_X86_REG_SI);
    out->width = out->height = out->limit[0] = out->limit[1] = 1;
    out->texels = scene->texel_count;
    out->key = ~color;
    scene->texels[scene->texel_count++] = color;
    c->first = scene->sprite_count++;
    s->captured = true;
}

/* The sun has a fixed size in pixels. Smoke and explosions scale with
   the distance up to a limit. ES:SI points to the offset of the center,
   flags, transparent color, largest size, size and pixels. */
static void sprite(SceneCapture *s, uc_engine *cpu, const uint8_t *m, bool scaled)
{
    s->captured = false;
    Scene *scene = current_scene(s);
    unsigned segment = reg(cpu, UC_X86_REG_ES), mesh = reg(cpu, UC_X86_REG_SI);
    SceneSprite *out = next_sprite(s, cpu, scene);
    if (!out)
        return;
    const uint8_t *p = m + addr(segment, mesh);
    bool packed = p[4] & 1;
    out->limit[0] = out->width = word(p + 10) << packed;
    out->limit[1] = out->height = word(p + 12);
    out->key = p[5];
    if (!texels(scene, out, m, segment, mesh, packed))
        return;
    SceneCommand *c = command(s, scene, m, SCENE_SPRITE, 0);
    if (!c)
        return;
    c->first = scene->sprite_count++;
    if (scaled) {
        const SceneView *view = &scene->views[c->view];
        float unit =
            sword(m + s->object.address + 0x20) * (float)(1 << (word(m + CODE + 0x26) & 15));
        float right = sword(p) * unit / 256, down = sword(p + 2) * unit / 256;
        out->center.x += right * view->camera[0][0] + down * view->camera[0][1];
        out->center.y += right * view->camera[1][0] + down * view->camera[1][1];
        out->center.z += right * view->camera[2][0] + down * view->camera[2][1];
        out->size[0] = out->width * unit / 512;
        out->size[1] = out->height * unit / 512;
        // The guest scales into a buffer of 110x88 pixels.
        out->limit[0] = fminf(word(p + 6) << packed, 110);
        out->limit[1] = fminf(word(p + 8), 88);
    }
    s->captured = true;
}

static void coverage(SceneCommand *c, const uint8_t *m)
{
    if (!m[CODE + 0x7b])
        return;
    const uint8_t *mask = m + WORK + word(m + CODE + 0x50);
    c->coverage = 0;
    for (int i = 0; i < 64; ++i)
        c->coverage += mask[i / 8] >> (i % 8) & 1;
}

/* Height of a point in the map in steps of 256 units. Columns run east,
   rows south. The guest keeps the regions around the camera in a ring. */
static int map_height(const uint8_t *m, int column, int row)
{
    const uint8_t *code = m + GROUND;
    int x = (column >> 4) - word(code + 0x6e) + 2, y = (row >> 4) - word(code + 0x70) + 2;
    if (x < 0 || x > 4 || y < 0 || y > 4)
        return MAP_NONE;
    unsigned region = (y + code[0x6d]) % 5 * 5 + (x + code[0x6c]) % 5;
    return m[addr(word(code + 0x48), MAP_TILES + region * 256 + (row & 15) * 16 + (column & 15))];
}

static int sign(int x)
{
    return (x > 0) - (x < 0);
}

/* One square of the map with the colors that the guest would pick */
static bool distant_cell(const SceneCapture *s, Scene *scene, const SceneView *view,
                         const uint8_t *m, int column, int row, int east, int north)
{
    enum { NW, NE, SE, SW };
    const uint8_t *code = m + GROUND;
    const int h[4] = {map_height(m, column, row - 1), map_height(m, column + 1, row - 1),
                      map_height(m, column + 1, row), map_height(m, column, row)};
    ScenePoint p[4];
    // Leave out what lies beyond one side of the view.
    float x_low = (view->left - view->cx) / view->focal,
          x_high = (view->right + 1 - view->cx) / view->focal;
    float y_low = (view->top - view->cy) / view->focal,
          y_high = (view->bottom + 1 - view->cy) / view->focal;
    if (s->widen_x > 1) { // A quarter of the panorama
        x_low = -1.01f;
        x_high = 1.01f;
        y_low = -INFINITY;
        y_high = INFINITY;
    }
    unsigned outside = 31;
    for (int i = 0; i < 4; ++i) {
        if (h[i] >= MAP_NONE)
            return true;
        p[i] = (ScenePoint){east + (i == NE || i == SE) * MAP_GRID, (float)view->up - h[i] * 256,
                            north + (i == NW || i == NE) * MAP_GRID};
        float c[3];
        for (int j = 0; j < 3; ++j)
            c[j] = p[i].x * view->camera[0][j] + p[i].y * view->camera[1][j] +
                   p[i].z * view->camera[2][j];
        outside &= (c[2] <= 0) | (c[0] < x_low * c[2]) << 1 | (c[0] > x_high * c[2]) << 2 |
                   (c[1] < y_low * c[2]) << 3 | (c[1] > y_high * c[2]) << 4;
    }
    if (outside)
        return true;
    float x = east + MAP_GRID / 2, z = north + MAP_GRID / 2;
    float distance = sqrtf(x * x + z * z), range = (float)DISTANT * MAP_GRID;
    int coverage = 64 * fminf(1, 4 * (1 - distance / range));
    if (coverage <= 0)
        return true;

    // Two bits for the kind of ground in each square of 4x4 points
    unsigned kinds = m[addr(word(code + 0x4a), MAP_COLORS + (row >> 2) * 32 + (column >> 4))];
    unsigned base = 0xd0 + (kinds >> (6 - 2 * (column >> 2 & 3)) & 3) * 8;
    if (distance >= (float)(65536u << (word(code + 0x164) & 15)))
        base += 0x18; // Haze
    uint8_t northeast = base + 2 - sign(h[NE] - h[NW]) - sign(h[NE] - h[SE]);
    uint8_t southwest = base + 5 + sign(h[SW] - h[NW]) + sign(h[SW] - h[SE]);
    bool plane = h[SW] + h[NE] == h[NW] + h[SE];
    if (plane && (h[SW] == h[NW] || h[SW] == h[SE])) {
        SceneCommand *c = command(s, scene, m, SCENE_POLYGON, 4);
        if (!c)
            return false;
        c->color = (column ^ row) & 1 ? northeast : southwest;
        c->coverage = coverage;
        c->distant = true;
        memcpy(&scene->points[c->first], p, sizeof p);
        return true;
    }
    // The diagonal runs from northwest to southeast. Start with the far side.
    bool from_southwest = east + north + MAP_GRID > 0;
    for (int i = 0; i < 2; ++i) {
        SceneCommand *c = command(s, scene, m, SCENE_POLYGON, 3);
        if (!c)
            return false;
        bool upper = i ^ from_southwest;
        c->color = upper ? northeast : southwest;
        c->coverage = coverage;
        c->distant = true;
        const ScenePoint corners[] = {p[NW], p[upper ? NE : SW], p[SE]};
        memcpy(&scene->points[c->first], corners, sizeof corners);
    }
    return true;
}

/* The guest draws hills up to 48 km away, but only 12 km when it flies
   low and 3 km close to the ground. Put all hills in memory behind them. */
static void distant_hills(SceneCapture *s, const uint8_t *m)
{
    Scene *scene = current_scene(s);
    SceneView view = read_view(s, m);
    view.up = dword(m + GROUND + 0x158); // Like the guest's own hills
    int east = (view.east + MAP_ORIGIN) & 0x1ffffff, north = (view.north + MAP_ORIGIN) & 0x1ffffff;
    int column = east / MAP_GRID, row = MAP_SIZE - 1 - north / MAP_GRID;
    s->hills = true;
    // From the outside to the inside, so near squares cover those behind.
    for (int i = 2 * DISTANT; i >= 0; --i)
        for (int j = 2 * DISTANT; j >= 0; --j) {
            int x = column + (i & 1 ? -(i + 1) / 2 : i / 2),
                y = row + (j & 1 ? -(j + 1) / 2 : j / 2);
            if (x < 0 || y < 1 || x >= MAP_SIZE - 1 || y >= MAP_SIZE)
                continue;
            if (!distant_cell(s, scene, &view, m, x, y, x * MAP_GRID - east,
                              (MAP_SIZE - 1 - y) * MAP_GRID - north))
                return;
        }
}

/* A flat or shaded part of the ground, before clipping. AL has the
   color, DS:SI the count and offsets of the points, BX their start. */
static void ground(SceneCapture *s, uc_engine *cpu, const uint8_t *m)
{
    s->captured = false;
    unsigned ds = reg(cpu, UC_X86_REG_DS), si = reg(cpu, UC_X86_REG_SI);
    unsigned base = reg(cpu, UC_X86_REG_BX), count = word(m + addr(ds, si));
    if (ds != GROUND_DATA || count < 3 || count > 4)
        return;
    if (s->hills && base == 0x0c65) {
        s->captured = true; // The distant hills replace the coarsest grid.
        return;
    }
    ScenePoint points[4];
    uint8_t shades[4];
    const SceneView view = read_view(s, m);
    for (unsigned i = 0; i < count; ++i) {
        unsigned ref = word(m + addr(ds, (uint16_t)(si + 2 + 2 * i)));
        if (!ground_point(s, &view, m, base, ref, &points[i]))
            return;
        shades[i] = m[addr(ds, base + ref + 12)];
    }
    Scene *scene = current_scene(s);
    SceneCommand *c = command(s, scene, m, SCENE_POLYGON, count);
    if (!c)
        return;
    c->color = reg(cpu, UC_X86_REG_AX);
    c->ground = true;
    c->shaded = m[CODE + 0x82cb];
    if (c->shaded)
        memcpy(c->shades, shades, count);
    else
        coverage(c, m);
    memcpy(&scene->points[c->first], points, count * sizeof *points);
    s->captured = true;
}

static void begin(SceneCapture *s, uc_engine *cpu, const uint8_t *m, unsigned kind, bool haze)
{
    s->captured = false;
    Scene *scene = current_scene(s);
    const uint8_t *code = m + CODE;
    if (kind == SCENE_HORIZON) {
        SceneCommand *c = command(s, scene, m, kind, 0);
        if (!c)
            return;
        s->hills = false;
        scene->horizon[c->view] = (SceneHorizon){m[WORK + 0x346e], m[WORK + 0x346d], haze};
        s->captured = true;
        return;
    }
    unsigned ds = reg(cpu, UC_X86_REG_DS), si = reg(cpu, UC_X86_REG_SI);
    unsigned count = word(m + addr(ds, si)) + (kind == SCENE_LINE);
    if (count < 2 || count > 64)
        return;
    SceneCommand *c = command(s, scene, m, kind, count);
    if (!c)
        return;
    c->cull = kind == SCENE_POLYGON && code[0x7a];
    if (kind == SCENE_POLYGON) {
        coverage(c, m);
        // Leaves out roads and runways
        c->ground = s->object.valid && s->object.terrain &&
                    (c->color == SCENE_WATER || c->color == SCENE_LAND);
    }
    for (unsigned i = 0; i < count; ++i)
        scene->points[c->first + i] =
            point(s, &scene->views[c->view], m, word(m + addr(ds, (uint16_t)(si + 2 + 2 * i))));
    s->captured = true;
}

/* Tag the pixels until the routine returns to its caller. */
static void owned(SceneCapture *s, uc_engine *cpu, const uint8_t *m, bool far)
{
    if (!s->end && s->captured) {
        unsigned stack = addr(reg(cpu, UC_X86_REG_SS), reg(cpu, UC_X86_REG_SP));
        unsigned segment = far ? word(m + stack + 2) : CODE / 16;
        s->end = addr(segment, word(m + stack));
        set_tag(s, s->history[s->current].id);
    }
}

/* The driver starts with a table of its entries. Each begins with a
   three byte stub that patches the caller to skip it next time. */
static void find_driver(SceneCapture *s, const uint8_t *m)
{
    // Tracers, lines, text in two flavors and the circle of missile seekers
    static const uint8_t routines[SCENE_SYMBOLS] = {8, 11, 19, 20, 22, 25, 42};
    s->driver = addr(word(m + CODE + 0x29c2), 0);
    for (int i = 0; i < SCENE_SYMBOLS; ++i)
        s->hud[i] = s->driver + word(m + s->driver + 2 * routines[i]) + 3;
}

void scene_block(SceneCapture *s, uc_engine *cpu, const uint8_t *m, uint32_t pc)
{
    // Interrupts can leave the driver in the middle of a symbol.
    if (s->symbols == pc) {
        s->symbols = 0;
        set_tag(s, 0);
    }
    bool entry = s->driver && pc - s->driver < 0x3000 && !s->symbols && !s->end;
    for (int i = 0; entry && i < SCENE_SYMBOLS; ++i)
        if (pc == s->hud[i]) {
            unsigned stack = addr(reg(cpu, UC_X86_REG_SS), reg(cpu, UC_X86_REG_SP));
            s->symbols = addr(word(m + stack + 2), word(m + stack));
            set_tag(s, SCENE_HUD);
        }
    if (s->end == pc) {
        s->end = 0;
        set_tag(s, 0);
    }
    if (pc == GROUND + 0x38e0 && s->supported && !s->end)
        distant_hills(s, m);
    if (pc - CODE >= 0x10000)
        return;
    switch (pc - CODE) {
    case 0x069b: // Horizon with haze, calls 1066
    case 0x1066: // Sky and ground
    case 0x9790: // Connected lines
    case 0x97d3: // Visible line segment
    case 0xa0ce: // Polygon
    case 0xa257: // Visible part of a polygon
    case 0x1d26: // Distant object
    case 0x1d6e: // Object
    case 0x91b4: // Terrain tile
    case 0x1f01: // Distant object as a single pixel
    case 0x7389: // Sprite of a fixed size
    case 0x7618: // Sprite scaled by distance
    case 0x8826: // Part of the ground
        break;
    default:
        return;
    }
    if (!s->checked) {
        s->checked = true;
        s->supported = supported(m);
        if (!s->supported)
            fprintf(stderr, "Unknown FALCONCD.EXE, using the original 3D graphics\n");
    }
    if (!s->supported)
        return;
    switch (pc - CODE) {
    case 0x069b:
    case 0x1066:
        if (!s->end) {
            find_driver(s, m);
            begin(s, cpu, m, SCENE_HORIZON, pc == CODE + 0x069b);
            owned(s, cpu, m, false);
        }
        break;
    case 0xa0ce:
        begin(s, cpu, m, SCENE_POLYGON, false);
        break;
    case 0x9790:
        begin(s, cpu, m, SCENE_LINE, false);
        break;
    case 0x1d26:
    case 0x1d6e:
    case 0x91b4:
        place(s, cpu, m, pc == CODE + 0x91b4);
        break;
    case 0xa257:
        owned(s, cpu, m, false);
        break;
    case 0x8826:
        if (!s->end) {
            ground(s, cpu, m);
            owned(s, cpu, m, true);
        }
        break;
    case 0x1f01:
        if (!s->end) {
            dot(s, cpu, m);
            owned(s, cpu, m, false);
        }
        break;
    case 0x7389:
    case 0x7618:
        if (!s->end) {
            sprite(s, cpu, m, pc == CODE + 0x7618);
            owned(s, cpu, m, false);
        }
        break;
    case 0x97d3:
        if (!s->end && s->captured) {
            s->end = CODE + 0x980c;
            set_tag(s, s->history[s->current].id);
        }
        break;
    }
}

void scene_flip(SceneCapture *s)
{
    s->flipped = s->history[s->current].command_count != 0;
}

const Scene *scene_find(const SceneCapture *s, uint8_t id)
{
    for (unsigned i = 0; id && i < SCENE_HISTORY; ++i)
        if (s->history[i].id == id)
            return &s->history[i];
    return NULL;
}
