/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "clock.h"
#include "dos.h"
#include "ems.h"
#include "joystick.h"
#include "mission.h"
#include "replay.h"
#include "mz.h"
#include "vga.h"
#include "sound.h"
#include "keyboard.h"
#include "player_trace.h"
#include "native.h"
#include "panorama.h"
#include "vr.h"
#include "cpu.h"
#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint64_t ms;
    const char *path;
    bool window; // Otherwise the VGA page
} Capture;

/* A page with the matching view of the world */
typedef struct {
    VgaPage page;
    uint8_t scene; // Zero for 2D graphics
    SceneView view;
    uint64_t ns; // Wall clock
} Frame;

/* In VR the emulation has its own thread. The main thread owns the
   window, OpenGL and the headset. */
typedef struct {
    SDL_Mutex *lock;
    SDL_Condition *saved;
    Frame next, shown;
    const Panorama *panorama; // Of the shown frame
    bool fresh, finished, quit;
    const char *screenshot; // The emulation waits until it is saved
    bool save_failed;
    SDL_Event events[256];
    unsigned event_read, event_write;
    float mouse_x, mouse_y;
} Shared;

typedef struct {
    uc_engine *cpu;
    uint8_t *mem;
    Dos dos;
    Ems ems;
    Sound sound;
    Joystick joystick;
    SDL_Gamepad *gamepad; // Belongs to the main thread
    Replay replay;
    Mission mission;
    PlayerTrace player;
    uint64_t start_ms;
    SceneCapture scene;
    PanoramaCapture *panorama;
    float look[2]; // Yaw and pitch in degrees to test the panorama
    SDL_Window *window;
    int width, height;
    SDL_GLContext gl;       // Native 3D graphics
    SDL_Renderer *renderer; // Original pixels only, without OpenGL
    bool classic, wide, in_vr;
    Vr *vr;
    Shared shared;
    SDL_Texture *texture;
    int page_height;
    Vga vga;
    uint8_t mode;
    uint64_t next_frame, next_tick, period;
    bool pit_high;
    uint8_t pit_low;
    uint32_t blocks, stride, resume; // Blocks run, and between two looks at the clock
    unsigned irq;
    bool done;
    int result;
    Capture captures[64];
    unsigned capture, capture_count;
    int mouse_x, mouse_y, buttons;
    uint16_t keys[64];
    unsigned front, back;
    uint8_t scan, scans[128];
    unsigned key_read, key_write;
    uint16_t mouse_cs, mouse_ip, mouse_mask, mouse_events;
    int mouse_dx, mouse_dy;
    uint16_t count[4], last_x[4], last_y[4];
    bool fault;
    uint8_t ports[65536];
} Host;

static void stop(Host *h, int result)
{
    h->done = true;
    h->result = result;
    uc_emu_stop(h->cpu);
}

static bool bios(Host *h, unsigned num, Regs *r)
{
    uint8_t *m = h->mem;
    unsigned ah = r->ax >> 8, al = r->ax & 255;
    switch (num) {
    case 0x10:
        switch (ah) {
        case 0:
            h->mode = m[0x449] = al & 127;
            if (al == 19)
                vga_reset(&h->vga);
            break;
        case 0x0f:
            r->ax = (h->mode == 19 ? 0x2800 : 0x5000) | h->mode;
            r->bx &= 255;
            break;
        case 0x1a:
            r->ax = 0x1a;
            r->bx = 8;
            break;
        case 0x0e:
            putchar(al);
            break;
        case 0x10:
            if (al == 0x12 || al == 0x17) {
                if ((unsigned)r->bx + r->cx > 256)
                    return false;
                if (addr(r->es, r->dx) + r->cx * 3 > RAM)
                    return false;
                uint8_t *p = m + addr(r->es, r->dx);
                if (al == 0x12) {
                    for (int i = 0; i < r->cx * 3; i++)
                        h->vga.dac[r->bx * 3 + i] = p[i] & 63;
                } else
                    memcpy(p, h->vga.dac + r->bx * 3, r->cx * 3);
            }
            break;
        case 1:
        case 2:
        case 6:
        case 9:
        case 0xb:
            break;
        default:
            return false;
        }
        break;
    case 0x11:
        r->ax = word(m + 0x410);
        break;
    case 0x12:
        r->ax = 640;
        break;
    case 0x15:
        r->flags |= 1;
        r->ax = 0x8600;
        break;
    case 0x16:
        if (ah == 2)
            r->ax = m[0x417];
        else if (ah == 0 || ah == 1 || ah == 16 || ah == 17) {
            if (h->front == h->back) {
                r->flags |= 64;
                r->ax = 0;
            } else {
                r->flags &= ~64;
                r->ax = h->keys[h->front % 64];
                if (!(ah & 1))
                    h->front++;
            }
        } else
            return false;
        break;
    case 0x1a:
        r->dx = word(m + 0x46c);
        r->cx = word(m + 0x46e);
        r->ax = 0;
        r->flags &= ~1;
        break;
    case 0x20:
        stop(h, 0);
        break;
    case 0x21:
        if (ah == 0x4c || ah == 0) {
            stop(h, ah ? al : 0);
            break;
        }
        if (!dos_int(&h->dos, h->cpu, m, r))
            return false;
        if (*h->replay.wait_open && !strcmp(h->replay.wait_open, h->dos.opened)) {
            h->replay.wait_open[0] = 0;
            h->replay.epoch = clock_ms();
        }
        if (*h->dos.opened)
            mission_opened(&h->mission, h->dos.opened);
        break;
    case 0x2f:
        if (r->ax == 0x1500) {
            r->bx = 1;
            r->cx = 3;
        } else if (r->ax == 0x150b) {
            r->ax = r->cx == 3;
            r->bx = 0xadad;
        } else if (r->ax == 0x150c)
            r->bx = 0x0217;
        else if (r->ax == 0x150d)
            m[addr(r->es, r->bx)] = 3;
        else if (r->ax == 0x4300 || r->ax == 0x1600)
            r->ax &= 0xff00;
        else
            return false;
        break;
    case 0x33:
        switch (r->ax) {
        case 0:
            h->mouse_mask = 0;
            r->ax = 0xffff;
            r->bx = 2;
            break;
        case 3:
            r->bx = h->buttons;
            r->cx = h->mouse_x;
            r->dx = h->mouse_y;
            break;
        case 4:
            h->mouse_x = r->cx;
            h->mouse_y = r->dx;
            break;
        case 5:
        case 6: {
            unsigned index = (r->bx & 1) * 2 + r->ax - 5;
            r->ax = h->buttons;
            r->bx = h->count[index];
            h->count[index] = 0;
            r->cx = h->last_x[index];
            r->dx = h->last_y[index];
            break;
        }
        case 0xb:
            r->cx = h->mouse_dx;
            r->dx = h->mouse_dy;
            h->mouse_dx = h->mouse_dy = 0;
            break;
        case 0xc:
            h->mouse_mask = r->cx;
            h->mouse_cs = r->es;
            h->mouse_ip = r->dx;
            break;
        case 1:
        case 2:
        case 7:
        case 8:
        case 0xf:
            break;
        default:
            return false;
        }
        break;
    case 0x67:
        return ems_int(&h->ems, m, r);
    default:
        return false;
    }
    return true;
}

static void interrupt(uc_engine *cpu, uint32_t num, void *user)
{
    Host *h = user;
    Regs r = {0};
    int ids[] = {UC_X86_REG_AX,     UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX,
                 UC_X86_REG_DS,     UC_X86_REG_ES, UC_X86_REG_SI, UC_X86_REG_DI,
                 UC_X86_REG_EFLAGS, UC_X86_REG_CS, UC_X86_REG_IP};
    void *values[] = {&r.ax, &r.bx, &r.cx,    &r.dx, &r.ds, &r.es,
                      &r.si, &r.di, &r.flags, &r.cs, &r.ip};
    uc_reg_read_batch(cpu, ids, values, SDL_arraysize(ids));
    if (h->dos.trace && num != 0 && num != 0x16 && num != 0x33 && num != 0x1a)
        fprintf(stderr, "%04x:%04x INT %02x AX=%04x BX=%04x CX=%04x DX=%04x DS=%04x ES=%04x\n",
                r.cs, r.ip, num, r.ax, r.bx, r.cx, r.dx, r.ds, r.es);
    /* Overflow is part of the guest projection math. Its installed INT 0
       handler saturates AX and advances the saved IP past the divide. */
    if (num == 0 && word(h->mem + 2) != 0xf000) {
        h->resume = addr(r.cs, r.ip);
        h->fault = true;
        uc_emu_stop(cpu);
        return;
    }
    if (!bios(h, num, &r)) {
        fprintf(stderr, "Unhandled INT %02x at %04x:%04x AX=%04x BX=%04x CX=%04x DX=%04x\n", num,
                r.cs, r.ip, r.ax, r.bx, r.cx, r.dx);
        stop(h, 1);
        return;
    }
    uc_reg_write_batch(cpu, ids, values, 9);
}

/* Pass the visible page to the main thread. */
static void publish(Host *h)
{
    Shared *s = &h->shared;
    SDL_LockMutex(s->lock);
    vga_read(&h->vga, &s->next.page);
    const Scene *scene = h->classic ? NULL : scene_find(&h->scene, native_scene_id(&s->next.page));
    s->next.scene = scene ? scene->id : 0;
    if (scene)
        s->next.view = scene->views[0];
    s->next.ns = SDL_GetTicksNS();
    s->fresh = true;
    SDL_UnlockMutex(s->lock);
}

static uint32_t in_port(uc_engine *cpu, uint32_t port, int size, void *user)
{
    Host *h = user;
    (void)cpu;
    (void)size;
    switch (port) {
    case 0x3da:
    case 0x3ba:
        return clock_ns() % 14285714 < 1200000 ? 9 : 0;
    case 0x60:
        return h->scan;
    case 0x201:
        return joystick_read(&h->joystick);
    case 0x40:
        return (clock_ns() * 1193182 / 1000000000) & 255;
    case 0x220:
    case 0x228:
    case 0x388:
    case 0x22c:
    case 0x22a:
    case 0x22e:
        return sound_in(&h->sound, port);
    default:
        /* An unused ISA slot reads high. Falcon probes 210h before 220h. */
        if (port >= 0x210 && port < 0x280)
            return 0xff;
        return port >= 0x3c0 && port <= 0x3df ? vga_in(&h->vga, port) : h->ports[port];
    }
}
static void out_port(uc_engine *cpu, uint32_t port, int size, uint32_t value, void *user)
{
    Host *h = user;
    (void)size;
    if (port >= 0x3c0 && port <= 0x3df) {
        for (int i = 0; i < size; i++)
            vga_out(&h->vga, port + i, value >> (8 * i));
        if (port + size > 0x3d5 && port <= 0x3d5 && (h->vga.index[2] & ~1) == 0x0c) {
            if (h->panorama)
                panorama_show(h->panorama, h->scene.history[h->scene.current].id);
            scene_flip(&h->scene);
            if (h->in_vr && h->mode == 19 && h->vga.index[2] == 0x0d)
                publish(h); // Both halves of the address are set.
        }
        return;
    }

    h->ports[port] = value;
    switch (port) {
    case 0x43:
        if ((value & 0xf0) == 0x30)
            h->pit_high = false;
        break;
    case 0x40:
        if (h->pit_high) {
            unsigned div = h->pit_low | ((value & 255) << 8);
            if (div)
                h->sound.pit_rate = 1193182 / div;
            h->period = (div ? div : 65536) * SDL_NS_PER_SECOND / 1193182;
            h->next_tick = clock_ns() + h->period;
            // Speech and effects take an interrupt for each sample.
            h->stride = h->period < SDL_NS_PER_MS ? 128 : 2048;
        } else
            h->pit_low = value;
        h->pit_high = !h->pit_high;
        break;
    case 0x201:
        joystick_trigger(&h->joystick);
        break;
    default:
        sound_out(&h->sound, cpu, port, value, clock_ns());
        break;
    }
}

static bool save_page(Host *h, const char *path)
{
    SDL_Surface *s = SDL_CreateSurface(VGA_WIDTH, vga_height(&h->vga), SDL_PIXELFORMAT_ARGB8888);
    if (!s)
        return false;
    vga_render(&h->vga, s->pixels, s->pitch / sizeof(uint32_t));
    bool ok = SDL_SavePNG(s, path);
    SDL_DestroySurface(s);
    return ok;
}

static bool save_window(const char *path, int width, int height)
{
    SDL_Surface *s = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
    if (!s)
        return false;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
    bool ok = SDL_FlipSurface(s, SDL_FLIP_VERTICAL) && SDL_SavePNG(s, path);
    SDL_DestroySurface(s);
    return ok;
}

static bool present_native(Host *h, const char *screenshot)
{
    int width, height;
    if (!SDL_GetWindowSizeInPixels(h->window, &width, &height))
        return false;
    SDL_FRect box = display_box(width, height);
    NativeArea area = {box.x, box.y, box.w, box.h};
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    static VgaPage page;
    vga_read(&h->vga, &page);
    native_upload(&page);
    const Scene *scene = h->classic ? NULL : scene_find(&h->scene, native_scene_id(&page));
    const Panorama *panorama =
        h->panorama && scene ? panorama_acquire(h->panorama, scene->id) : NULL;
    if (scene && panorama) {
        float camera[16], look[16], all[16];
        native_camera(&scene->views[0], camera);
        matrix_look(h->look[0], h->look[1], look);
        matrix_multiply(camera, look, all);
        glViewport(area.x, area.y, area.width, area.height);
        native_panorama(panorama, all);
    } else if (scene)
        native_scene(scene, area);
    if (!panorama || !(h->look[0] || h->look[1]))
        native_overlay(scene ? scene->id : 0, area);
    if (screenshot && !save_window(screenshot, width, height))
        return false;
    GLenum e = glGetError();
    if (e != GL_NO_ERROR)
        return SDL_SetError("OpenGL error 0x%x", e);
    return SDL_GL_SwapWindow(h->window);
}

static bool present_classic(Host *h, const char *screenshot)
{
    int height = vga_height(&h->vga), w, h_px;
    if (!h->texture || h->texture->h != height) {
        SDL_DestroyTexture(h->texture);
        h->texture = SDL_CreateTexture(h->renderer, SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_STREAMING, VGA_WIDTH, height);
        if (!h->texture || !SDL_SetTextureScaleMode(h->texture, SDL_SCALEMODE_NEAREST))
            return false;
    }
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(h->texture, NULL, &pixels, &pitch))
        return false;
    vga_render(&h->vga, pixels, pitch / sizeof(uint32_t));
    SDL_UnlockTexture(h->texture);
    if (!SDL_GetRenderOutputSize(h->renderer, &w, &h_px))
        return false;
    SDL_FRect box = display_box(w, h_px);
    if (!SDL_RenderClear(h->renderer) || !SDL_RenderTexture(h->renderer, h->texture, NULL, &box))
        return false;
    if (screenshot) {
        SDL_Surface *s = SDL_RenderReadPixels(h->renderer, NULL);
        bool ok = s && SDL_SavePNG(s, screenshot);
        SDL_DestroySurface(s);
        if (!ok)
            return false;
    }
    return SDL_RenderPresent(h->renderer);
}

static bool present(Host *h, const char *screenshot)
{
    int height = vga_height(&h->vga);
    if (h->dos.trace && h->page_height != height)
        fprintf(stderr, "VGA %dx%d CRTC[09]=%02x\n", VGA_WIDTH, height, h->vga.crtc[9]);
    h->page_height = height;
    return h->gl ? present_native(h, screenshot) : present_classic(h, screenshot);
}

/* Prefer OpenGL. Without it the original pixels still work. */
static bool open_window(Host *h)
{
    const char *title = "Falcon 3.0 Gold";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    // The mirror of an eye cannot be scaled into a multisampled window.
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, !h->in_vr);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, h->in_vr ? 0 : 4);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
    h->window = SDL_CreateWindow(title, h->width, h->height, flags | SDL_WINDOW_OPENGL);
    if (h->window && (h->gl = SDL_GL_CreateContext(h->window))) {
        SDL_GL_SetSwapInterval(0); // Never block the emulation.
        if (native_init()) {
            if (h->dos.trace)
                fprintf(stderr, "OpenGL %s\n", (const char *)glGetString(GL_RENDERER));
            return true;
        }
        SDL_SetError("Cannot set up the native renderer");
        SDL_GL_DestroyContext(h->gl);
        h->gl = NULL;
    }
    fprintf(stderr, "No OpenGL 3.3, using the original 3D graphics: %s\n", SDL_GetError());
    SDL_DestroyWindow(h->window);
    h->window = SDL_CreateWindow(title, h->width, h->height, flags);
    return h->window && (h->renderer = SDL_CreateRenderer(h->window, NULL));
}

/* Alt+Enter. Only the main thread may change the window. */
static bool window_key(Host *h, const SDL_Event *e)
{
    if ((e->type != SDL_EVENT_KEY_DOWN && e->type != SDL_EVENT_KEY_UP) ||
        e->key.key != SDLK_RETURN || !(e->key.mod & SDL_KMOD_ALT))
        return false;
    if (e->key.down && !e->key.repeat)
        SDL_SetWindowFullscreen(h->window,
                                !(SDL_GetWindowFlags(h->window) & SDL_WINDOW_FULLSCREEN));
    return true;
}

/* Use one gamepad at a time. SDL only sends input from open ones. */
static void gamepad_device(Host *h, const SDL_Event *e)
{
    if (e->type == SDL_EVENT_GAMEPAD_REMOVED && h->gamepad &&
        e->gdevice.which == SDL_GetGamepadID(h->gamepad)) {
        SDL_CloseGamepad(h->gamepad);
        h->gamepad = NULL;
    } else if (e->type != SDL_EVENT_GAMEPAD_ADDED)
        return;
    if (h->gamepad)
        return;
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count && !h->gamepad; i++)
        h->gamepad = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
    if (h->gamepad && h->dos.trace)
        fprintf(stderr, "gamepad %s\n", SDL_GetGamepadName(h->gamepad));
}

static void guest_event(Host *h, const SDL_Event *event)
{
    SDL_Event e = *event;
    if (e.type == SDL_EVENT_QUIT) {
        stop(h, 0);
        return;
    }
    joystick_event(&h->joystick, &e);
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
        if (h->dos.trace)
            fprintf(stderr, "key sc %x repeat %x\n", e.key.scancode, e.key.repeat);
        if (e.key.repeat)
            return;
        if (e.key.scancode == SDL_SCANCODE_SCROLLLOCK) {
            h->classic ^= e.key.down;
            return;
        }
        unsigned sc = e.key.scancode;
        uint8_t scan = sc < SDL_arraysize(scan_table) ? scan_table[sc] : 0;
        if (!scan)
            return;
        if (h->key_write - h->key_read < 128)
            h->scans[h->key_write++ % 128] = scan | (e.key.down ? 0 : 128);
        if (e.key.down && word(h->mem + 9 * 4 + 2) == 0xf000 && h->back - h->front < 64)
            h->keys[h->back++ % 64] = scan << 8 | (e.key.key < 128 ? e.key.key : 0);
        h->mem[0x417] =
            (!!(e.key.mod & SDL_KMOD_RSHIFT)) | ((!!(e.key.mod & SDL_KMOD_LSHIFT)) << 1) |
            ((!!(e.key.mod & SDL_KMOD_CTRL)) << 2) | ((!!(e.key.mod & SDL_KMOD_ALT)) << 3);
    }
    if (e.type == SDL_EVENT_MOUSE_MOTION) {
        int w, height;
        SDL_GetWindowSize(h->window, &w, &height);
        SDL_FRect box = display_box(w, height);
        if (box.w < 1 || box.h < 1)
            return;
        h->mouse_events |= 1;
        h->mouse_dx += e.motion.xrel * 320 / box.w;
        h->mouse_dy += e.motion.yrel * 480 / box.h;
        h->mouse_x = SDL_clamp((int)((e.motion.x - box.x) * 320 / box.w) * 2, 0, 639);
        h->mouse_y = SDL_clamp((int)((e.motion.y - box.y) * 200 / box.h), 0, 199);
        if (h->dos.trace)
            fprintf(stderr, "mouse %d %d mask %x\n", h->mouse_x, h->mouse_y, h->mouse_mask);
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        int b = e.button.button == 1 ? 1 : 2;
        unsigned index = (b - 1) * 2 + !e.button.down;
        h->count[index]++;
        h->last_x[index] = h->mouse_x;
        h->last_y[index] = h->mouse_y;
        h->mouse_events |= 2 << index;
        if (e.button.down)
            h->buttons |= b;
        else
            h->buttons &= ~b;
    }
}

static bool is_input(const SDL_Event *e)
{
    return e->type >= SDL_EVENT_KEY_DOWN && e->type < SDL_EVENT_JOYSTICK_AXIS_MOTION;
}

static void events(Host *h)
{
    /* The way to a mission belongs to the host. Input of the player would
       only lead it astray. */
    bool guided = mission_active(&h->mission);
    SDL_Event step;
    while (mission_next(&h->mission, h->cpu, h->mem, clock_ms() - h->start_ms, h->window, &step))
        guest_event(h, &step);
    while (h->replay.file && !*h->replay.wait_open &&
           clock_ms() - h->replay.epoch >= h->replay.at) {
        bool ok = true;
        if (h->in_vr)
            guest_event(h, &h->replay.event);
        else
            ok = SDL_PushEvent(&h->replay.event);
        if (!ok || !replay_next(&h->replay, h->window)) {
            stop(h, 1);
            return;
        }
    }
    SDL_Event e;
    if (h->in_vr) {
        Shared *s = &h->shared;
        SDL_LockMutex(s->lock);
        while (!h->done && s->event_read != s->event_write) {
            const SDL_Event *next = &s->events[s->event_read++ % SDL_arraysize(s->events)];
            if (!guided || !is_input(next))
                guest_event(h, next);
        }
        SDL_UnlockMutex(s->lock);
        return;
    }
    while (!h->done && SDL_PollEvent(&e)) {
        gamepad_device(h, &e);
        if (!window_key(h, &e) && (!guided || !is_input(&e)))
            guest_event(h, &e);
    }
}

/* Lets the main thread save the picture for the left eye. */
static bool save_eye(Host *h, const char *path)
{
    Shared *s = &h->shared;
    publish(h);
    SDL_LockMutex(s->lock);
    s->screenshot = path;
    while (s->screenshot)
        SDL_WaitCondition(s->saved, s->lock);
    bool ok = !s->save_failed;
    SDL_UnlockMutex(s->lock);
    return ok || SDL_SetError("Cannot save %s", path);
}

static void poll(Host *h, uc_engine *cpu, uint64_t pc)
{
    uint64_t now = clock_ns();
    if (now >= h->next_frame) {
        sound_flush(&h->sound, now);
        events(h);
        joystick_update(&h->joystick, now);
        if (h->done)
            return;
        // Nobody watches a virtual clock.
        bool ok = true;
        if (h->mode == 19 && h->in_vr)
            publish(h);
        else if (h->mode == 19 && !clock_virtual)
            ok = present(h, NULL);
        while (ok && h->capture < h->capture_count &&
               clock_ms() - h->start_ms >= h->captures[h->capture].ms) {
            const Capture *c = &h->captures[h->capture++];
            if (h->mode != 19) {
                fprintf(stderr, "No VGA graphics for %s\n", c->path);
                stop(h, 1);
                return;
            }
            ok = !c->window ? save_page(h, c->path)
                 : h->in_vr ? save_eye(h, c->path)
                            : present(h, c->path);
            if (ok && h->capture == h->capture_count) {
                stop(h, 0);
                return;
            }
        }
        if (!ok) {
            fprintf(stderr, "Render failed: %s\n", SDL_GetError());
            stop(h, 1);
            return;
        }
        h->next_frame = now + SDL_NS_PER_SECOND / 70;
    }
    unsigned ticks = (now / 1000) * 1193182 / 65536000000ull;
    put(h->mem + 0x46c, ticks);
    put(h->mem + 0x46e, ticks >> 16);
    bool mouse = h->mouse_events & h->mouse_mask;
    if (mouse || h->key_read != h->key_write || now >= h->next_tick ||
        (h->sound.deadline && now >= h->sound.deadline)) {
        uint32_t flags;
        uc_reg_read(cpu, UC_X86_REG_EFLAGS, &flags);
        if (!(flags & 0x200))
            return;
        if (h->key_read != h->key_write) {
            h->irq = 9;
            h->scan = h->scans[h->key_read++ % 128];
            if (h->dos.trace)
                fprintf(stderr, "irq 9 scan %x\n", h->scan);
        } else if (mouse) {
            h->irq = 256;
            if (h->dos.trace)
                fprintf(stderr, "callback %04x:%04x\n", h->mouse_cs, h->mouse_ip);
        } else if (h->sound.deadline && now >= h->sound.deadline) {
            h->irq = 15;
            h->sound.deadline = 0;
            sound_repeat(&h->sound, cpu, now);
        } else {
            h->irq = 8;
            h->next_tick += h->period;
            if (h->next_tick + 55000000 < now)
                h->next_tick = now + h->period;
        }
        if (h->irq != 256 && word(h->mem + h->irq * 4 + 2) == 0xf000) {
            h->irq = 0;
            return;
        }
        h->resume = pc;
        uc_emu_stop(cpu);
    }
}

static void block(uc_engine *cpu, uint64_t pc, uint32_t size, void *user)
{
    Host *h = user;
    (void)size;
    clock_step();
    if (++h->blocks % h->stride == 0) {
        poll(h, cpu, pc);
        if (h->done || h->irq)
            return; // The guest has yet to run this block.
    }
    if (h->player.file)
        player_trace_block(&h->player, cpu, h->mem, h->vga.dac, pc);
    scene_block(&h->scene, cpu, h->mem, pc);
    if (h->panorama && h->scene.supported)
        panorama_block(h->panorama, cpu, h->mem, &h->ems, pc, scene_next(&h->scene));
}

static void enter_irq(Host *h)
{
    if (h->irq != 256) {
        h->resume = cpu_interrupt(h->cpu, h->mem, h->irq, h->resume);
        h->irq = 0;
        return;
    }
    /* INT 33h function 0Ch calls a far procedure with the event in
       registers. Point an unused vector at it, then build a PUSHA frame
       for the BIOS return stub. */
    uint8_t *vector = h->mem + 255 * 4;
    uint16_t offset = word(vector), segment = word(vector + 2);
    put(vector, h->mouse_ip);
    put(vector + 2, h->mouse_cs);
    h->resume = cpu_interrupt(h->cpu, h->mem, 255, h->resume);
    put(vector, offset);
    put(vector + 2, segment);
    h->irq = 0;
    int regs[] = {UC_X86_REG_AX, UC_X86_REG_CX, UC_X86_REG_DX, UC_X86_REG_BX,
                  UC_X86_REG_SP, UC_X86_REG_BP, UC_X86_REG_SI, UC_X86_REG_DI,
                  UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS};
    uint16_t old[SDL_arraysize(regs)];
    void *saved[SDL_arraysize(regs)];
    for (size_t i = 0; i < SDL_arraysize(regs); ++i)
        saved[i] = &old[i];
    uc_reg_read_batch(h->cpu, regs, saved, SDL_arraysize(regs));
    uint16_t sp = old[4], ss = old[10];
    for (int i = 0; i < 10; ++i) {
        sp -= 2;
        put(h->mem + addr(ss, sp), old[i]);
    }
    sp -= 2;
    put(h->mem + addr(ss, sp), 0xf000);
    sp -= 2;
    put(h->mem + addr(ss, sp), 0x100);
    old[0] = h->mouse_events;
    old[1] = h->mouse_x;
    old[2] = h->mouse_y;
    old[3] = h->buttons;
    old[4] = sp;
    old[6] = h->mouse_dx;
    old[7] = h->mouse_dy;
    uc_reg_write_batch(h->cpu, regs, saved, 5);
    uc_reg_write_batch(h->cpu, regs + 6, saved + 6, 2);
    h->mouse_events = 0;
}

static int emulate(Host *h)
{
    while (!h->done) {
        uc_err e = uc_emu_start(h->cpu, h->resume, RAM, 0, 0);
        if (h->done)
            break;
        if (e || (!h->irq && !h->fault)) {
            uint16_t cs, ip;
            uc_reg_read(h->cpu, UC_X86_REG_CS, &cs);
            uc_reg_read(h->cpu, UC_X86_REG_IP, &ip);
            fprintf(stderr, "Stopped at %04x:%04x: Unicorn: %s\n", cs, ip, uc_strerror(e));
            return 1;
        }
        h->fault = false;
        enter_irq(h);
    }
    return h->result;
}

static int SDLCALL emulation_thread(void *user)
{
    Host *h = user;
    int result = emulate(h);
    SDL_LockMutex(h->shared.lock);
    h->shared.finished = true;
    SDL_UnlockMutex(h->shared.lock);
    return result;
}

/* Distances in meters. The symbols of the HUD are focused far away, so
   they stay on their targets when the head moves. */
static const float hud_distance = 500, cockpit_distance = 0.8f, screen_distance = 2;

static void draw_eye(void *user, const float clip[16])
{
    const Host *h = user;
    const Frame *f = &h->shared.shown;
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (h->shared.panorama) {
        // The seat is the guest's camera. One world unit is half a foot.
        const float scale[16] = {
            SCENE_METERS, 0, 0, 0, 0, SCENE_METERS, 0, 0, 0, 0, SCENE_METERS, 0, 0, 0, 0, 1};
        float world[16];
        matrix_multiply(clip, scale, world);
        native_panorama(h->shared.panorama, world);
        native_symbols(f->scene, &f->view, hud_distance, cockpit_distance, clip);
        native_layer(NATIVE_FRAME, f->scene, &f->view, cockpit_distance, clip);
    } else if (f->page.height) {
        // A flat 4:3 screen, 60 degrees wide
        const SceneView view = {.cx = VGA_WIDTH / 2 - .5f,
                                .cy = f->page.height / 2.f - .5f,
                                .focal = VGA_WIDTH / 2 / .57735f};
        const float aspect[16] = {1, 0, 0, 0, 0, VGA_WIDTH * .75f / f->page.height, 0, 0, 0, 0, 1,
                                  0, 0, 0, 0, 1};
        float screen[16];
        matrix_multiply(clip, aspect, screen);
        native_layer(NATIVE_ALL, 0, &view, screen_distance, screen);
    }
}

/* Take the latest page. Keep the last one for a moment if its panorama
   is not there yet, or show the page alone if there is none. */
static void take_frame(Host *h)
{
    Shared *s = &h->shared;
    SDL_LockMutex(s->lock);
    if (s->fresh) {
        const Panorama *panorama = panorama_acquire(h->panorama, s->next.scene);
        if (panorama || !s->next.scene || !s->panorama ||
            s->next.ns - s->shown.ns > 200 * SDL_NS_PER_MS) {
            s->shown = s->next;
            s->panorama = panorama;
            s->fresh = false;
            native_upload(&s->shown.page);
        }
    }
    SDL_UnlockMutex(s->lock);
}

/* A stick moves far more often than the emulation looks at it. */
static bool merge_axis(Shared *s, const SDL_Event *e)
{
    if (e->type != SDL_EVENT_GAMEPAD_AXIS_MOTION)
        return false;
    for (unsigned i = s->event_read; i != s->event_write; i++) {
        SDL_Event *old = &s->events[i % SDL_arraysize(s->events)];
        if (old->type == e->type && old->gaxis.axis == e->gaxis.axis) {
            *old = *e;
            return true;
        }
    }
    return false;
}

static void forward_events(Host *h)
{
    Shared *s = &h->shared;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        gamepad_device(h, &e);
        if (window_key(h, &e))
            continue;
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_PAUSE) {
            if (h->vr)
                vr_recenter(h->vr);
            continue;
        }
        s->quit |= e.type == SDL_EVENT_QUIT;
        switch (e.type) {
        case SDL_EVENT_MOUSE_MOTION: {
            // The window does not show where the pointer is on the page.
            int width, height;
            SDL_GetWindowSize(h->window, &width, &height);
            SDL_FRect box = display_box(width, height);
            s->mouse_x = SDL_clamp(s->mouse_x + e.motion.xrel, 0, box.w);
            s->mouse_y = SDL_clamp(s->mouse_y + e.motion.yrel, 0, box.h);
            e.motion.x = box.x + s->mouse_x;
            e.motion.y = box.y + s->mouse_y;
            break;
        }
        case SDL_EVENT_QUIT:
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_GAMEPAD_REMOVED:
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            break;
        default:
            continue;
        }
        SDL_LockMutex(s->lock);
        if (merge_axis(s, &e))
            ; // Replaced the position in the queue.
        else if (s->event_write - s->event_read < SDL_arraysize(s->events))
            s->events[s->event_write++ % SDL_arraysize(s->events)] = e;
        else if (e.type == SDL_EVENT_QUIT) // Never lose this one.
            s->events[(s->event_write - 1) % SDL_arraysize(s->events)] = e;
        SDL_UnlockMutex(s->lock);
    }
}

/* The page as the regular window shows it, without a headset */
static void draw_flat(Host *h, int width, int height)
{
    const Shared *s = &h->shared;
    SDL_FRect box = display_box(width, height);
    NativeArea area = {box.x, box.y, box.w, box.h};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!s->shown.page.height)
        return;
    if (s->panorama) {
        float camera[16];
        native_camera(&s->shown.view, camera);
        glViewport(area.x, area.y, area.width, area.height);
        native_panorama(s->panorama, camera);
    }
    native_overlay(s->panorama ? s->shown.scene : 0, area);
}

static int run_vr(Host *h)
{
    Shared *s = &h->shared;
    s->lock = SDL_CreateMutex();
    s->saved = SDL_CreateCondition();
    SDL_InitSubSystem(SDL_INIT_AUDIO); // Otherwise the other thread does it.
    if (!clock_virtual)
        SDL_SetWindowRelativeMouseMode(h->window, true);
    SDL_Thread *thread = NULL;
    if (s->lock && s->saved)
        thread = SDL_CreateThread(emulation_thread, "emulation", h);
    if (!thread) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    for (bool finished = false; !finished;) {
        forward_events(h);
        take_frame(h);
        VrResult result = h->vr ? vr_frame(h->vr, draw_eye, h) : VR_IDLE;
        if (result == VR_LOST) {
            fprintf(stderr, "Continuing without VR: %s\n", SDL_GetError());
            vr_destroy(h->vr);
            h->vr = NULL;
            result = VR_IDLE;
        }
        int width, height;
        SDL_GetWindowSizeInPixels(h->window, &width, &height);
        if (result == VR_IDLE)
            draw_flat(h, width, height);
        else
            vr_mirror(h->vr, width, height);
        SDL_LockMutex(s->lock);
        // A headset that nobody wears never asks for a picture.
        if (s->screenshot && (s->quit || ((result == VR_FRAME || !h->vr) && !s->fresh))) {
            s->save_failed = s->quit || !save_window(s->screenshot, width, height);
            s->screenshot = NULL;
            SDL_SignalCondition(s->saved);
        }
        finished = s->finished;
        SDL_UnlockMutex(s->lock);
        GLenum e = glGetError();
        if (e != GL_NO_ERROR)
            fprintf(stderr, "OpenGL error 0x%x\n", e);
        SDL_GL_SwapWindow(h->window);
        if (result == VR_IDLE)
            SDL_Delay(10);
    }
    int result;
    SDL_WaitThread(thread, &result);
    SDL_DestroyCondition(s->saved);
    SDL_DestroyMutex(s->lock);
    return result;
}

static int run(Host *h, const char *dir, const char *saves)
{
    if (!dos_init(&h->dos, dir, saves)) {
        fprintf(stderr,
                "Expected Falcon Gold with game.gld and writable saves in %s.\n"
                "Run nix run .#extract or pass an installed game directory.\n",
                dir);
        return 1;
    }
    if (mission_active(&h->mission) && !dos_exists(&h->dos, h->mission.name)) {
        fprintf(stderr, "No Red Flag mission %s in %s or its saves\n", h->mission.name, dir);
        return 1;
    }
    char *path = NULL;
    if (SDL_asprintf(&path, "%s/FALCONCD.EXE", dir) < 0)
        goto sdl_error;
    size_t len;
    uint8_t *file = SDL_LoadFile(path, &len);
    SDL_free(path);
    if (!file) {
        fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
    h->mem = aligned_alloc(4096, RAM);
    if (!h->mem)
        return 1;
    uint8_t *m = h->mem;
    memset(m, 0, RAM);
    MzEntry entry;
    unsigned base = (PSP + 16) * 16;
    const char *err = mz_load(file, len, PSP + 16, m + base, END_SEG * 16 - base, &entry);
    SDL_free(file);
    if (err) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    for (int i = 0; i < 256; i++) {
        put(m + 4 * i, i);
        put(m + 4 * i + 2, 0xf000);
        m[0xf0000 + i] = 0xcf;
    }
    /* Return from the mouse callback via POP ES, POP DS, POPA, IRET. */
    const uint8_t mouse_return[] = {0x07, 0x1f, 0x61, 0xcf};
    memcpy(m + 0xf0100, mouse_return, sizeof mouse_return);
    put(m + 0x410, 0x21);
    put(m + 0x413, 640);
    put(m + 0x463, 0x3d4);
    m[0x449] = h->mode = 3;
    uint8_t *psp = m + PSP * 16;
    put(psp, 0x20cd);
    put(psp + 2, END_SEG);
    put(psp + 0x16, PSP);
    psp[0x81] = 13;
    put(psp + 0x2c, 0x700);
    const char env[] = "COMSPEC=C:\\COMMAND.COM\0BLASTER=A220 I7 D1 T3\0\0\1\0C:\\FALCONCD.EXE";
    memcpy(m + 0x7000, env, sizeof env);
    if (!SDL_Init(SDL_INIT_VIDEO) || !open_window(h))
        goto sdl_error;
    if (h->in_vr && (!h->gl || !(h->vr = vr_create(h->window)))) {
        fprintf(stderr, "VR: %s\n", SDL_GetError());
        return 1;
    }
    if (h->in_vr) // The headset does not need the window in front.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // A replay brings its own input.
    if (!h->replay.file && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        fprintf(stderr, "No gamepads: %s\n", SDL_GetError());
    scene_init(&h->scene, &h->vga.tag);
    if (h->wide && !(h->panorama = panorama_create())) {
        fprintf(stderr, "Cannot set up the panorama\n");
        return 1;
    }
    uc_engine *cpu = NULL;
    uc_err e = uc_open(UC_ARCH_X86, UC_MODE_16, &cpu);
    h->cpu = cpu;
    if (e)
        goto error;
    if ((e = uc_mem_map_ptr(cpu, 0, 0xa0000, UC_PROT_ALL, m)) || (e = vga_map(&h->vga, cpu)) ||
        (e = uc_mem_map_ptr(cpu, 0xb0000, RAM - 0xb0000, UC_PROT_ALL, m + 0xb0000)))
        goto error;
    uint32_t flags = 0x202;
    int ids[] = {UC_X86_REG_CS, UC_X86_REG_SS, UC_X86_REG_SP,
                 UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_EFLAGS};
    void *vals[] = {&entry.cs, &entry.ss, &entry.sp, &entry.psp, &entry.psp, &flags};
    if ((e = uc_reg_write_batch(cpu, ids, vals, 6)))
        goto error;
    uc_hook hook;
    if ((e = uc_hook_add(cpu, &hook, UC_HOOK_INTR, interrupt, h, 1, 0)) ||
        (e = uc_hook_add(cpu, &hook, UC_HOOK_INSN, in_port, h, 1, 0, UC_X86_INS_IN)) ||
        (e = uc_hook_add(cpu, &hook, UC_HOOK_INSN, out_port, h, 1, 0, UC_X86_INS_OUT)) ||
        (e = uc_hook_add(cpu, &hook, UC_HOOK_BLOCK, block, h, 1, 0)))
        goto error;
    SDL_HideCursor();
    if (h->replay.file && !replay_next(&h->replay, h->window))
        return 1;
    h->replay.epoch = h->start_ms = clock_ms();
    h->period = 65536 * SDL_NS_PER_SECOND / 1193182;
    h->stride = 2048;
    h->next_tick = clock_ns() + h->period;
    h->resume = addr(entry.cs, entry.ip);
    return h->in_vr ? run_vr(h) : emulate(h);
error:
    fprintf(stderr, "Unicorn: %s\n", uc_strerror(e));
    return 1;
sdl_error:
    fprintf(stderr, "SDL: %s\n", SDL_GetError());
    return 1;
}

int main(int argc, char **argv)
{
    static Host h;
    h.dos.root = h.dos.save = -1;
    h.dos.trace = getenv("FALCON_TRACE") != NULL;
    h.sound.pit_rate = 11025;
    h.sound.rate = 11025;
    h.sound.block_samples = 1;
    h.width = 960;
    h.height = 720;
    const char *replay = NULL, *trace = NULL, *saves = NULL;
    const char *usage =
        "Usage: falcon-sdl3 [--mission NAME] [--replay FILE] [--snapshot MS PNG]\n"
        "                   [--screenshot MS PNG] [--size WxH] [--vr] [--classic] [--saves DIR]\n"
        "                   [--trace-player FILE] [--virtual-clock] [--no-speckle]\n"
        "                   [GAME_DIRECTORY]\n"
        "Run Falcon 3.0 Gold from a GOG installation (default: local/Falcon Gold).\n"
        "Use --mission to fly a Red Flag mission such as LESSON1, without the menus.\n"
        "Use --classic to start with the original 3D graphics. Scroll Lock switches.\n"
        "Use --no-speckle to leave out the marks on the ground at low altitude.\n"
        "Use --vr for an OpenXR headset. Pause recenters the view.\n"
        "Use --look YAW,PITCH to turn the camera in degrees, for testing.\n"
        "Use --saves to keep changes in another directory than falcon-saves in the game.\n"
        "Use --replay to send timed SDL events and --snapshot to save a VGA page.\n"
        "Use --screenshot to save the window. Repeat either in time order. The last one exits.\n"
        "Use --trace-player to record F-16 draws in a new file for falcon-viewer.\n"
        "Use --virtual-clock for reproducible replays that ignore the wall clock.\n";
    int i = 1;
    while (i < argc && argv[i][0] == '-') {
        const char *arg = argv[i++];
        if (!strcmp(arg, "--"))
            break;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
            fputs(usage, stdout);
            return 0;
        }
        bool window = !strcmp(arg, "--screenshot");
        if ((window || !strcmp(arg, "--snapshot")) && i + 1 < argc) {
            char *end;
            uint64_t ms = strtoul(argv[i++], &end, 10);
            if (*end || !ms || ms > UINT32_MAX || h.capture_count == SDL_arraysize(h.captures) ||
                (h.capture_count && ms < h.captures[h.capture_count - 1].ms))
                goto invalid;
            h.captures[h.capture_count++] = (Capture){ms, argv[i++], window};
        } else if (!strcmp(arg, "--size") && i < argc) {
            char extra;
            if (sscanf(argv[i++], "%dx%d%c", &h.width, &h.height, &extra) != 2 || h.width < 160 ||
                h.height < 120 || h.width > 16384 || h.height > 16384)
                goto invalid;
        } else if (!strcmp(arg, "--virtual-clock"))
            clock_virtual = true;
        else if (!strcmp(arg, "--classic"))
            h.classic = true;
        else if (!strcmp(arg, "--no-speckle"))
            native_speckle(false);
        else if (!strcmp(arg, "--vr"))
            h.in_vr = h.wide = true;
        else if (!strcmp(arg, "--look") && i < argc) {
            char extra;
            if (sscanf(argv[i++], "%f,%f%c", &h.look[0], &h.look[1], &extra) != 2)
                goto invalid;
            h.wide = true;
        } else if (!strcmp(arg, "--mission") && i < argc) {
            if (!mission_init(&h.mission, argv[i++]))
                goto invalid;
        } else if (!strcmp(arg, "--saves") && i < argc)
            saves = argv[i++];
        else if (!strcmp(arg, "--replay") && i < argc)
            replay = argv[i++];
        else if (!strcmp(arg, "--trace-player") && i < argc)
            trace = argv[i++];
        else
            goto invalid;
    }
    if (argc - i > 1)
        goto invalid;
    if (replay && !(h.replay.file = fopen(replay, "r"))) {
        perror(replay);
        return 1;
    }
    if (trace && !(h.player.file = fopen(trace, "wx"))) {
        perror(trace);
        if (h.replay.file)
            fclose(h.replay.file);
        return 1;
    }
    int result = run(&h, i < argc ? argv[i] : "local/Falcon Gold", saves);
    if (h.replay.file)
        fclose(h.replay.file);
    if (h.player.file) {
        bool failed = h.player.failed || ferror(h.player.file);
        if (fclose(h.player.file) || failed) {
            fprintf(stderr, "Cannot write player trace %s\n", trace);
            result = 1;
        } else
            fprintf(stderr, "Captured %u F-16 draws in %s\n", h.player.draws, trace);
    }
    if (h.cpu)
        uc_close(h.cpu);
    panorama_destroy(h.panorama);
    ems_close(&h.ems);
    free(h.mem);
    dos_close(&h.dos);
    sound_destroy(&h.sound);
    vr_destroy(h.vr);
    if (h.gl) {
        native_quit();
        SDL_GL_DestroyContext(h.gl);
    }
    SDL_CloseGamepad(h.gamepad);
    SDL_DestroyTexture(h.texture);
    SDL_DestroyRenderer(h.renderer);
    SDL_DestroyWindow(h.window);
    SDL_Quit();
    return result;
invalid:
    fputs(usage, stderr);
    return 2;
}
