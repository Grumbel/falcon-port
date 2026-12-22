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
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i)
        if (memcmp(m + CODE + known[i].addr, known[i].code, sizeof known[i].code))
            return false;
    return true;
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
    s->flipped = false;
    return scene;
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
        delta[i] = (int32_t)((word(a) | (uint32_t)word(a + 2) << 16) -
                             (word(b) | (uint32_t)word(b + 2) << 16));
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

static void begin(SceneCapture *s, uc_engine *cpu, const uint8_t *m, unsigned kind, bool haze)
{
    s->captured = false;
    Scene *scene = &s->history[s->current];
    if (s->flipped || !scene->id)
        scene = next_scene(s);
    const uint8_t *code = m + CODE;
    if (kind == SCENE_HORIZON) {
        SceneCommand *c = command(s, scene, m, kind, 0);
        if (!c)
            return;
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
    if (kind == SCENE_POLYGON && code[0x7b]) {
        const uint8_t *mask = m + WORK + word(code + 0x50);
        c->coverage = 0;
        for (int i = 0; i < 64; ++i)
            c->coverage += mask[i / 8] >> (i % 8) & 1;
    }
    for (unsigned i = 0; i < count; ++i)
        scene->points[c->first + i] =
            point(s, &scene->views[c->view], m, word(m + addr(ds, (uint16_t)(si + 2 + 2 * i))));
    s->captured = true;
}

/* Tag the pixels until the routine returns to its near caller. */
static void owned(SceneCapture *s, uc_engine *cpu, const uint8_t *m)
{
    if (!s->end && s->captured) {
        unsigned stack = addr(reg(cpu, UC_X86_REG_SS), reg(cpu, UC_X86_REG_SP));
        s->end = CODE + word(m + stack);
        set_tag(s, s->history[s->current].id);
    }
}

/* The driver starts with a table of its entries. Each begins with a
   three byte stub that patches the caller to skip it next time. */
static void find_driver(SceneCapture *s, const uint8_t *m)
{
    static const uint8_t routines[] = {19, 20, 22, 25};
    s->driver = addr(word(m + CODE + 0x29c2), 0);
    for (int i = 0; i < 4; ++i)
        s->hud[i] = s->driver + word(m + s->driver + 2 * routines[i]) + 3;
}

void scene_block(SceneCapture *s, uc_engine *cpu, const uint8_t *m, uint32_t pc)
{
    if (s->driver) {
        bool inside = pc - s->driver < 0x3000;
        if (s->symbols && !inside) {
            s->symbols = false;
            set_tag(s, 0);
        }
        if (inside && !s->end)
            for (int i = 0; i < 4; ++i)
                if (pc == s->hud[i]) {
                    s->symbols = true;
                    set_tag(s, SCENE_HUD);
                }
    }
    if (pc - CODE >= 0x10000)
        return;
    if (s->end == pc) {
        s->end = 0;
        set_tag(s, 0);
    }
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
            owned(s, cpu, m);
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
        owned(s, cpu, m);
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
