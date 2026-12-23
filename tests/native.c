/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "native.h"
#include "glutil.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static Vga vga;
static VgaPage page;
static SceneCapture capture;

static unsigned pixel(int x, int y)
{
    uint8_t p[4];
    glReadPixels(x * 4 + 2, (199 - y) * 4 + 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return p[0] << 16 | p[1] << 8 | p[2];
}

static void concave(void)
{
    const float p[][3] = {{0, 0, 5}, {4, 0, 5}, {4, 4, 5}, {2, 1, 5}, {0, 4, 5}};
    uint8_t order[9];
    assert(triangulate(p, 5, order) == 9);
    float area = 0;
    for (int i = 0; i < 9; i += 3) {
        const float *a = p[order[i]], *b = p[order[i + 1]], *c = p[order[i + 2]];
        float part = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        assert(part > 0);
        area += part;
    }
    assert(area == 20);
}

/* A shaded triangle of the height field, rounded like the guest does */
static void ground(void)
{
    enum { CODE = 0x177c0, WORK = 0x731e0, GROUND = 0x9ca0, DATA = 0x69d10, POINTS = 0x1465 };
    static uint8_t mem[0x110000];
    static SceneCapture s;
    uint8_t tag = 0;
    scene_init(&s, &tag);
    s.checked = s.supported = true;
    for (int i = 0; i < 3; ++i)
        put(mem + WORK + 0x3820 + 8 * i, 0x7fff);
    mem[CODE + 0x82cb] = 1;
    put(mem + GROUND + 0x4323, -5); // First column and row
    put(mem + GROUND + 0x43d1, 6);
    put(mem + GROUND + 0x436a, 100); // Position of the camera in its cell
    put(mem + GROUND + 0x4418, 50);
    put(mem + GROUND + 0x158, 2000); // Altitude
    memset(mem + DATA + 0x4769, 1, 64);
    const int refs[] = {0, 1, 9};
    put(mem + DATA, 3);
    for (int i = 0; i < 3; ++i) {
        uint8_t *point = mem + DATA + POINTS + 16 * refs[i];
        put(mem + DATA + 2 + 2 * i, 16 * refs[i]);
        put(point, (refs[i] % 8 - 5) * 0xccd - 100 + 2);
        put(point + 2, (2000 - 256) / 4 - 1);
        put(point + 4, (6 - refs[i] / 8) * 0xccd - 50);
        point[12] = 208 + i;
    }
    put(mem + 0x90000, 0x2506); // Return address
    put(mem + 0x90002, 0x9ca);
    uc_engine *cpu;
    assert(!uc_open(UC_ARCH_X86, UC_MODE_16, &cpu));
    const int ids[] = {UC_X86_REG_DS, UC_X86_REG_SI, UC_X86_REG_BX, UC_X86_REG_SS, UC_X86_REG_SP};
    const uint16_t values[] = {DATA / 16, 0, POINTS, 0x9000, 0};
    for (int i = 0; i < 5; ++i)
        assert(!uc_reg_write(cpu, ids[i], &values[i]));
    scene_block(&s, cpu, mem, CODE + 0x8826);
    const Scene *scene = &s.history[s.current];
    assert(scene->command_count == 1 && tag == scene->id);
    const SceneCommand *c = scene->commands;
    assert(c->kind == SCENE_POLYGON && c->shaded && c->count == 3 && c->shades[2] == 210);
    const ScenePoint *p = scene->points;
    assert(c->ground);
    assert(p[0].x == 4 * (-5 * 0xccd - 100) && p[0].y == 1744 && p[0].z == 4 * (6 * 0xccd - 50));
    assert(p[1].x == p[0].x + 4 * 0xccd && p[2].z == p[0].z - 4 * 0xccd);
    scene_block(&s, cpu, mem, 0x9ca0 + 0x2506);
    assert(!tag);

    // Other data stays in the units of the guest.
    put(mem + DATA + POINTS + 2, 3000);
    scene_block(&s, cpu, mem, CODE + 0x8826);
    assert(scene->command_count == 2 && fabsf(p[3].y - 12000) < 2);
    uc_close(cpu);
}

/* Hills beyond the grids of the guest, from the heights in its memory */
static void distant(void)
{
    enum { CODE = 0x177c0, WORK = 0x731e0, GROUND = 0x9ca0, DATA = 0x69d10, MAP = 0x80000 };
    enum { CELL = 0x3334 };
    static uint8_t mem[0x110000];
    static SceneCapture s;
    uint8_t tag = 0;
    scene_init(&s, &tag);
    s.checked = s.supported = true;
    for (int i = 0; i < 3; ++i)
        put(mem + WORK + 0x3820 + 8 * i, 0x7fff); // Level and facing north
    put(mem + CODE + 0x10, 319);
    put(mem + CODE + 0x12, 199);
    put(mem + CODE + 0x14, 160);
    put(mem + CODE + 0x16, 100);
    put(mem + CODE + 0x1a, 320);
    // In the center of the world, at column 256 and row 255
    put(mem + GROUND + 0x158, 2000);
    put(mem + GROUND + 0x48, MAP / 16);
    put(mem + GROUND + 0x4a, MAP / 16);
    put(mem + GROUND + 0x6e, 16);
    put(mem + GROUND + 0x70, 15);
    mem[GROUND + 0x6c] = 3; // The ring starts in the middle.
    mem[GROUND + 0x6d] = 4;
    memset(mem + MAP + 0x1f40, 0x60, 25 * 256);
    // Four points around a square 20 rows ahead, in the region at row 14
    uint8_t *region = mem + MAP + 0x1f40 + ((1 + 4) % 5 * 5 + (2 + 3) % 5) * 256;
    region[11 * 16] = region[11 * 16 + 1] = region[10 * 16] = 4;
    region[10 * 16 + 1] = 9;
    mem[MAP + 0x4040 + (235 >> 2) * 32 + 16] = 0x40; // Second kind of ground

    uc_engine *cpu;
    assert(!uc_open(UC_ARCH_X86, UC_MODE_16, &cpu));
    scene_block(&s, cpu, mem, GROUND + 0x38e0);
    const Scene *scene = &s.history[s.current];
    const SceneCommand *c = scene->commands;
    const ScenePoint *p = scene->points;
    assert(!tag && scene->command_count == 2 && c[0].distant && c[1].distant);
    // The far half first, facing the camera, both in the haze and solid
    assert(c[0].color == 0xd0 + 8 + 0x18 && c[1].color == 0xd0 + 8 + 0x18 + 5);
    assert(c[0].count == 3 && c[0].coverage == 64);
    assert(p[0].x == 0 && p[0].y == 2000 - 4 * 256 && p[0].z == 21 * CELL);
    assert(p[1].x == CELL && p[1].y == 2000 - 9 * 256 && p[1].z == 21 * CELL);
    assert(p[4].x == 0 && p[4].z == 20 * CELL);

    // They replace the coarsest grid.
    const int ids[] = {UC_X86_REG_DS, UC_X86_REG_SI, UC_X86_REG_BX, UC_X86_REG_SS, UC_X86_REG_SP};
    const uint16_t values[] = {DATA / 16, 0, 0xc65, 0x9000, 0};
    for (int i = 0; i < 5; ++i)
        assert(!uc_reg_write(cpu, ids[i], &values[i]));
    put(mem + DATA, 3);
    scene_block(&s, cpu, mem, CODE + 0x8826);
    assert(scene->command_count == 2 && tag == scene->id);
    scene_block(&s, cpu, mem, 0);

    // Nothing lies behind the camera or beyond the regions in memory.
    put(mem + WORK + 0x3820, -0x7fff);
    put(mem + WORK + 0x3820 + 16, -0x7fff);
    scene_block(&s, cpu, mem, GROUND + 0x38e0);
    assert(scene->command_count == 2);
    uc_close(cpu);
}

/* Pixels below the horizon that differ from the color of the ground */
static unsigned marked(const Scene *scene, const Panorama *panorama, unsigned color,
                       unsigned *light)
{
    static uint8_t p[1280 * 390 * 4];
    unsigned count = 0;
    *light = 0;
    glClear(GL_COLOR_BUFFER_BIT);
    if (panorama) {
        float camera[16];
        native_camera(&scene->views[0], camera);
        native_panorama(panorama, camera);
    } else
        native_scene(scene, (NativeArea){0, 0, 1280, 800});
    glReadPixels(0, 0, 1280, 390, GL_RGBA, GL_UNSIGNED_BYTE, p);
    for (int i = 0; i < 1280 * 390; ++i) {
        count += (unsigned)(p[4 * i] << 16 | p[4 * i + 1] << 8 | p[4 * i + 2]) != color;
        *light += p[4 * i] > 100 && p[4 * i + 1] > 100 && p[4 * i + 2] > 100;
    }
    return count;
}

/* Marks on water and land appear at low altitude and stay in the world. */
static void speckles(void)
{
    static Scene scene;
    static uint8_t before[1280 * 800 * 4], after[1280 * 800 * 4];
    scene.view_count = scene.command_count = 1;
    scene.views[0] = (SceneView){.right = 319,
                                 .bottom = 199,
                                 .cx = 160,
                                 .cy = 100,
                                 .focal = 318,
                                 .camera = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
                                 .north = -609526,
                                 .east = 1371607,
                                 .up = 300};
    scene.commands[0] = (SceneCommand){.kind = SCENE_HORIZON};
    page = (VgaPage){.height = 200};
    page.dac[3 * SCENE_WATER + 2] = 63;
    page.dac[3 * SCENE_LAND + 1] = 63;
    native_upload(&page);
    glViewport(0, 0, 1280, 800);
    Panorama panorama = {.camera = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    static Scene empty;
    for (int i = 0; i < PANORAMA_FACES; ++i)
        panorama.scene[i] = i ? &empty : &scene;
    unsigned light;
    for (int i = 0; i < 2; ++i) {
        const Panorama *wide = i ? &panorama : NULL;
        scene.horizon[0] = (SceneHorizon){1, SCENE_WATER, false};
        assert(marked(&scene, wide, 0x0000ff, &light) > 500 && light > 300);
        scene.horizon[0].ground = SCENE_LAND;
        assert(marked(&scene, wide, 0x00ff00, &light) > 500 && light > 100);
        scene.views[0].up = 10000;
        assert(!marked(&scene, wide, 0x00ff00, &light));
        scene.views[0].up = 300;
        native_speckle(false);
        assert(!marked(&scene, wide, 0x00ff00, &light));
        native_speckle(true);
    }

    // Moving the camera and a triangle the other way changes nothing on it.
    scene.horizon[0].ground = 0;
    scene.command_count = 1;
    scene.commands[0] = (SceneCommand){
        .kind = SCENE_POLYGON, .color = SCENE_WATER, .coverage = 64, .ground = true, .count = 3};
    const ScenePoint triangle[] = {{-400, 300, 500}, {400, 300, 500}, {0, 300, 1500}};
    memcpy(scene.points, triangle, sizeof triangle);
    marked(&scene, NULL, 0x0000ff, &light);
    assert(light > 50);
    glReadPixels(0, 0, 1280, 800, GL_RGBA, GL_UNSIGNED_BYTE, before);
    // The same place in the world as seen 100 units to the west
    scene.views[0].east -= 100;
    for (int i = 0; i < 3; ++i)
        scene.points[i].x += 100;
    // A projection that shifts everything back
    float camera[16], moved[16];
    const float shift[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -100, 0, 0, 1};
    native_camera(&scene.views[0], camera);
    matrix_multiply(camera, shift, moved);
    glClear(GL_COLOR_BUFFER_BIT);
    scene.horizon[0].sky = 0;
    panorama.scene[0] = &scene;
    native_speckle(true);
    native_panorama(&panorama, moved);
    glReadPixels(0, 0, 1280, 800, GL_RGBA, GL_UNSIGNED_BYTE, after);
    unsigned different = 0, bright = 0;
    for (int i = 0; i < 1280 * 800; ++i)
        // Only inside the triangle, around its center
        if (before[4 * i + 2] > 200 && after[4 * i + 2] > 200) {
            bright += before[4 * i] > 100;
            different += abs(before[4 * i] - after[4 * i]) > 100;
        }
    assert(bright > 50 && different < bright / 4);
}

int main(void)
{
    concave();
    ground();
    distant();
    assert(SDL_Init(SDL_INIT_VIDEO));
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_Window *window = SDL_CreateWindow("test", 1280, 800, SDL_WINDOW_OPENGL);
    assert(window);
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    assert(gl && native_init());

    // Sky above, ground below, a red square ahead and a back face over it.
    vga_reset(&vga);
    scene_init(&capture, &vga.tag);
    Scene *scene = &capture.history[1];
    scene->id = 7;
    scene->view_count = 1;
    scene->views[0] =
        (SceneView){0, 0, 319, 149, 160, 100, 318, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 0, 0, 0};
    scene->horizon[0] = (SceneHorizon){1, 2, false};
    const ScenePoint square[] = {{-10, -10, 100}, {10, -10, 100}, {10, 10, 100}, {-10, 10, 100}};
    for (int i = 0; i < 4; ++i) {
        scene->points[i] = square[i];
        scene->points[7 - i] = square[i];
    }
    scene->command_count = 3;
    scene->commands[0] = (SceneCommand){.kind = SCENE_HORIZON};
    scene->commands[1] = (SceneCommand){
        .kind = SCENE_POLYGON, .color = 3, .coverage = 64, .cull = true, .first = 0, .count = 4};
    scene->commands[2] = (SceneCommand){
        .kind = SCENE_POLYGON, .color = 4, .coverage = 64, .cull = true, .first = 4, .count = 4};
    static const uint8_t palette[][3] = {{0, 0, 0},  {0, 0, 63},  {0, 63, 0},
                                         {63, 0, 0}, {63, 63, 0}, {63, 63, 63}};
    memcpy(vga.dac, palette, sizeof palette);
    memset(vga.plane, 5, sizeof vga.plane);

    // The scene owns the page except for one column of four pixels.
    for (int p = 0; p < 4; ++p)
        memset(vga.mark[p], 7, 80 * 200);
    for (int y = 0; y < 200; ++y)
        for (int p = 0; p < 4; ++p)
            vga.mark[p][y * 80 + 10] = 0;
    vga_read(&vga, &page);
    const Scene *found = scene_find(&capture, native_scene_id(&page));
    native_upload(&page);
    assert(found == scene);
    NativeArea area = {0, 0, 1280, 800};
    glClearColor(1, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    native_scene(found, area);
    native_overlay(found ? found->id : 0, area);
    assert(pixel(100, 30) == 0x0000ff);
    assert(pixel(100, 120) == 0x00ff00);
    assert(pixel(160, 100) == 0xff0000);
    assert(pixel(130, 100) == 0xff0000 && pixel(126, 110) == 0x00ff00);
    assert(pixel(41, 30) == 0xffffff);
    assert(pixel(100, 170) == 0xff00ff); // Below the viewport

    // Shades run through the palette between the corners.
    scene->commands[1].shaded = true;
    memcpy(scene->commands[1].shades, (uint8_t[]){0, 1, 1, 0}, 4);
    native_scene(found, area);
    assert((pixel(160, 100) & 0xffff00) == 0 && abs((int)pixel(160, 100) - 128) < 8);
    assert(pixel(130, 100) < 16 && pixel(190, 100) > 240);
    scene->commands[1].shaded = false;

    // Marks of a forgotten scene show the original pixels.
    scene->id = 9;
    found = scene_find(&capture, native_scene_id(&page));
    assert(!found);
    native_overlay(found ? found->id : 0, area);
    assert(pixel(160, 100) == 0xffffff);

    // In space, the symbols can have another distance than the frame.
    memset(vga.mark[1], SCENE_HUD, 80 * 40);
    vga_read(&vga, &page);
    assert(native_scene_id(&page) == 7);
    native_upload(&page);
    float camera[16];
    native_camera(&scene->views[0], camera);
    for (int i = 0; i < 2; ++i) {
        glClear(GL_COLOR_BUFFER_BIT);
        if (i)
            native_layer(NATIVE_FRAME, 7, &scene->views[0], 2, camera);
        else
            native_symbols(7, &scene->views[0], 500, 2, camera);
        assert(pixel(101, 30) == (i ? 0xff00ff : 0xffffff));
        assert(pixel(41, 100) == (i ? 0xffffff : 0xff00ff));
        assert(pixel(102, 30) == 0xff00ff);
    }

    // A frame around the center hides symbols beyond it, also from the side.
    memset(vga.mark, 7, sizeof vga.mark);
    for (int y = 50; y <= 150; ++y)
        for (int x = 100; x <= 220; ++x)
            if (y == 50 || y == 150 || x == 100 || x == 220)
                vga.mark[x % 4][y * 80 + x / 4] = 0;
    for (int x = 80; x < 240; ++x)
        vga.mark[x % 4][90 * 80 + x / 4] = SCENE_HUD;
    vga.mark[0][90 * 80 + 25] = vga.mark[0][90 * 80 + 55] = 0;
    vga_read(&vga, &page);
    native_upload(&page);
    for (int i = 0; i < 2; ++i) {
        // Moving right by 40 pixels at the distance of the frame
        const float side[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -i * 80 / 318.f, 0, 0, 1};
        float moved[16];
        matrix_multiply(camera, side, moved);
        glClear(GL_COLOR_BUFFER_BIT);
        native_symbols(7, &scene->views[0], 50000, 2, moved);
        assert(pixel(90, 90) == (i ? 0xffffff : 0xff00ff) && pixel(230, 90) == 0xff00ff);
        assert(pixel(120, 90) == 0xffffff && pixel(170, 90) == 0xffffff);
        assert(pixel(200, 90) == (i ? 0xff00ff : 0xffffff));
    }

    // Symbols only stick to the world.
    vga.seq[4] = 6;
    vga.tag = SCENE_HUD;
    vga.mark[0][0] = 0;
    vga.mark[0][1] = 7;
    uc_engine *cpu;
    assert(!uc_open(UC_ARCH_X86, UC_MODE_16, &cpu) && !vga_map(&vga, cpu));
    assert(!uc_mem_write(cpu, 0xa0000, "\5\5", 2));
    assert(vga.mark[0][0] == 0 && vga.mark[0][1] == SCENE_HUD);
    uc_close(cpu);

    // A sprite of a fixed size with a transparent half
    memset(vga.mark, 7, sizeof vga.mark);
    vga_read(&vga, &page);
    native_upload(&page);
    scene->command_count = 2;
    scene->commands[1] = (SceneCommand){.kind = SCENE_SPRITE};
    scene->sprite_count = 1;
    scene->sprites[0] = (SceneSprite){.center = {0, 0, 7e6f},
                                      .size = {INFINITY, INFINITY},
                                      .limit = {20, 10},
                                      .width = 2,
                                      .height = 1,
                                      .key = 9};
    scene->texel_count = 2;
    scene->texels[0] = 3;
    scene->texels[1] = 9;
    Panorama panorama = {.camera = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (int i = 0; i < PANORAMA_FACES; ++i)
        panorama.scene[i] = scene;
    for (int i = 0; i < 2; ++i) {
        glClear(GL_COLOR_BUFFER_BIT);
        if (i)
            native_panorama(&panorama, camera);
        else
            native_scene(scene, area);
        assert(pixel(153, 98) == 0xff0000 && pixel(153, 103) == 0xff0000);
        assert(pixel(148, 98) == 0x0000ff && pixel(167, 98) == 0x0000ff);
        assert(pixel(153, 93) == 0x0000ff && pixel(153, 108) == 0x00ff00);
    }
    speckles();
    assert(glGetError() == GL_NO_ERROR);
    native_quit();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
