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

static Scene *next_scene(SceneCapture *s)
{
    uint8_t id = s->history[s->current].id + 1;
    s->current = (s->current + 1) % SCENE_HISTORY;
    Scene *scene = &s->history[s->current];
    scene->id = id ? id : 1;
    scene->point_count = scene->command_count = scene->view_count = 0;
    s->flipped = false;
    return scene;
}

static SceneView read_view(const uint8_t *code)
{
    return (SceneView){sword(code + 0x0c),    sword(code + 0x0e), sword(code + 0x10),
                       sword(code + 0x12),    sword(code + 0x14), sword(code + 0x16),
                       sword(code + 0x1a) - 2};
}

/* Returns null when the scene is full. The guest pixels remain untagged
   and stay visible. */
static SceneCommand *command(Scene *scene, const uint8_t *m, unsigned kind, unsigned count)
{
    SceneView view = read_view(m + CODE);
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

/* The guest rounds to whole units, which is visible at higher
   resolutions. Redo the rotation if the source vertex is at hand, and
   use the result only when it agrees with the guest. */
static ScenePoint point(const uint8_t *m, unsigned ref)
{
    const uint8_t *p = m + WORK + POINTS + ref;
    int guest[3] = {sword(p), sword(p + 2), sword(p + 4)};
    float exact[3];
    unsigned segment = word(m + CODE + 0x52), mesh = word(m + CODE + 0x56);
    const uint8_t *vertex =
        m + addr(segment, (uint16_t)(word(m + addr(segment, mesh) + 2) + ref / 16 * 6));
    const uint8_t *matrix = m + WORK + OBJECT;
    for (int i = 0; i < 3; ++i) {
        int dot = 0;
        for (int j = 0; j < 3; ++j)
            dot += sword(vertex + 2 * j) * (sword(matrix + 6 * j + 2 * i) / 2);
        exact[i] = dot / 16384.f + sword(matrix + 18 + 2 * i);
        if (fabsf(exact[i] - guest[i]) > 4)
            return (ScenePoint){guest[0], guest[1], guest[2]};
    }
    return (ScenePoint){exact[0], exact[1], exact[2]};
}

static void begin(SceneCapture *s, uc_engine *cpu, const uint8_t *m, unsigned kind, bool haze)
{
    s->captured = false;
    Scene *scene = &s->history[s->current];
    if (s->flipped || !scene->id)
        scene = next_scene(s);
    const uint8_t *code = m + CODE;
    if (kind == SCENE_HORIZON) {
        SceneCommand *c = command(scene, m, kind, 0);
        if (!c)
            return;
        const uint8_t *down = m + WORK + WORLD + 6;
        ScenePoint v = {sword(down), sword(down + 2), sword(down + 4)};
        float length = fmaxf(1, sqrtf(v.x * v.x + v.y * v.y + v.z * v.z));
        scene->horizon[c->view] = (SceneHorizon){
            {v.x / length, v.y / length, v.z / length}, m[WORK + 0x346e], m[WORK + 0x346d], haze};
        s->captured = true;
        return;
    }
    unsigned ds = reg(cpu, UC_X86_REG_DS), si = reg(cpu, UC_X86_REG_SI);
    unsigned count = word(m + addr(ds, si)) + (kind == SCENE_LINE);
    if (count < 2 || count > 64)
        return;
    SceneCommand *c = command(scene, m, kind, count);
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
        scene->points[c->first + i] = point(m, word(m + addr(ds, (uint16_t)(si + 2 + 2 * i))));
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

void scene_block(SceneCapture *s, uc_engine *cpu, const uint8_t *m, uint32_t pc)
{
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
