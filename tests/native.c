/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "native.h"
#include "glutil.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <assert.h>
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

int main(void)
{
    concave();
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
    scene->views[0] = (SceneView){0, 0, 319, 149, 160, 100, 318, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    scene->horizon[0] = (SceneHorizon){1, 2, false};
    const ScenePoint square[] = {{-10, -10, 100}, {10, -10, 100}, {10, 10, 100}, {-10, 10, 100}};
    for (int i = 0; i < 4; ++i) {
        scene->points[i] = square[i];
        scene->points[7 - i] = square[i];
    }
    scene->command_count = 3;
    scene->commands[0] = (SceneCommand){.kind = SCENE_HORIZON};
    scene->commands[1] = (SceneCommand){SCENE_POLYGON, 0, 3, 64, true, 0, 4};
    scene->commands[2] = (SceneCommand){SCENE_POLYGON, 0, 4, 64, true, 4, 4};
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
        native_layer(i ? NATIVE_FRAME : NATIVE_HUD, 7, &scene->views[0], i ? 2 : 500, camera);
        assert(pixel(101, 30) == (i ? 0xff00ff : 0xffffff));
        assert(pixel(41, 100) == (i ? 0xffffff : 0xff00ff));
        assert(pixel(102, 30) == 0xff00ff);
    }
    assert(glGetError() == GL_NO_ERROR);
    native_quit();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
