/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "dos.h"
#include "ems.h"
#include "replay.h"
#include "mz.h"
#include "vga.h"
#include "sound.h"
#include "keyboard.h"
#include "player_trace.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uc_engine *cpu;
    uint8_t *mem;
    Dos dos;
    Ems ems;
    Sound sound;
    Replay replay;
    PlayerTrace player;
    uint64_t start_ms;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    Vga vga;
    uint8_t mode;
    uint64_t next_frame, next_tick, period;
    bool pit_high;
    uint8_t pit_low;
    uint32_t blocks, resume;
    unsigned irq;
    bool done;
    int result;
    uint64_t snapshot_ms;
    const char *snapshot;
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
            h->replay.epoch = SDL_GetTicks();
        }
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

static uint32_t in_port(uc_engine *cpu, uint32_t port, int size, void *user)
{
    Host *h = user;
    (void)cpu;
    (void)size;
    switch (port) {
    case 0x3da:
    case 0x3ba:
        return SDL_GetTicksNS() % 14285714 < 1200000 ? 9 : 0;
    case 0x60:
        return h->scan;
    case 0x201:
        return 0xff;

    case 0x40:
        return (SDL_GetTicksNS() * 1193182 / 1000000000) & 255;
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
            h->next_tick = SDL_GetTicksNS() + h->period;
        } else
            h->pit_low = value;
        h->pit_high = !h->pit_high;
        break;
    default:
        sound_out(&h->sound, cpu, port, value, SDL_GetTicksNS());
        break;
    }
}

static bool present(Host *h, bool capture)
{
    int height = vga_height(&h->vga);
    if (!h->texture || h->texture->h != height) {
        if (h->dos.trace)
            fprintf(stderr, "VGA %dx%d CRTC[09]=%02x\n", VGA_WIDTH, height, h->vga.crtc[9]);
        SDL_DestroyTexture(h->texture);
        h->texture = SDL_CreateTexture(h->renderer, SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_STREAMING, VGA_WIDTH, height);
        if (!h->texture || !SDL_SetTextureScaleMode(h->texture, SDL_SCALEMODE_NEAREST))
            return false;
    }
    SDL_Surface *frame;
    if (!SDL_LockTextureToSurface(h->texture, NULL, &frame))
        return false;
    vga_render(&h->vga, frame->pixels, frame->pitch / sizeof(uint32_t));
    bool ok = !capture || SDL_SavePNG(frame, h->snapshot);
    SDL_UnlockTexture(h->texture);
    return ok && SDL_RenderClear(h->renderer) &&
           SDL_RenderTexture(h->renderer, h->texture, NULL, NULL) && SDL_RenderPresent(h->renderer);
}

static void events(Host *h)
{
    while (h->replay.file && !*h->replay.wait_open &&
           SDL_GetTicks() - h->replay.epoch >= h->replay.at) {
        if (!SDL_PushEvent(&h->replay.event) || !replay_next(&h->replay, h->renderer)) {
            stop(h, 1);
            return;
        }
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) {
            stop(h, 0);
            return;
        }
        if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
            if (h->dos.trace)
                fprintf(stderr, "key sc %x repeat %x\n", e.key.scancode, e.key.repeat);
            if (e.key.repeat)
                continue;
            if (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)) {
                if (e.key.down)
                    SDL_SetWindowFullscreen(
                        h->window, !(SDL_GetWindowFlags(h->window) & SDL_WINDOW_FULLSCREEN));
                continue;
            }
            unsigned sc = e.key.scancode;
            uint8_t scan = sc < SDL_arraysize(scan_table) ? scan_table[sc] : 0;
            if (!scan)
                continue;
            if (h->key_write - h->key_read < 128)
                h->scans[h->key_write++ % 128] = scan | (e.key.down ? 0 : 128);
            if (e.key.down && word(h->mem + 9 * 4 + 2) == 0xf000 && h->back - h->front < 64)
                h->keys[h->back++ % 64] = scan << 8 | (e.key.key < 128 ? e.key.key : 0);
            h->mem[0x417] =
                (!!(e.key.mod & SDL_KMOD_RSHIFT)) | ((!!(e.key.mod & SDL_KMOD_LSHIFT)) << 1) |
                ((!!(e.key.mod & SDL_KMOD_CTRL)) << 2) | ((!!(e.key.mod & SDL_KMOD_ALT)) << 3);
        }
        if (e.type == SDL_EVENT_MOUSE_MOTION) {
            SDL_ConvertEventToRenderCoordinates(h->renderer, &e);
            h->mouse_events |= 1;
            h->mouse_dx += e.motion.xrel;
            h->mouse_dy += e.motion.yrel * 2;
            h->mouse_x = SDL_clamp((int)e.motion.x * 2, 0, 639);
            h->mouse_y = SDL_clamp((int)(e.motion.y * 200 / 240), 0, 199);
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
}

static void block(uc_engine *cpu, uint64_t pc, uint32_t size, void *user)
{
    Host *h = user;
    (void)size;
    if (h->player.file)
        player_trace_block(&h->player, cpu, h->mem, h->vga.dac, pc);
    if (++h->blocks % 2048)
        return;
    uint64_t now = SDL_GetTicksNS();
    if (now >= h->next_frame) {
        sound_flush(&h->sound, now);
        events(h);
        if (h->done)
            return;
        bool capture = h->snapshot && SDL_GetTicks() - h->start_ms >= h->snapshot_ms;
        if (h->mode == 19 && !present(h, capture)) {
            fprintf(stderr, "Render failed: %s\n", SDL_GetError());
            stop(h, 1);
            return;
        }
        h->next_frame = now + SDL_NS_PER_SECOND / 70;
        if (capture) {
            fprintf(stderr, "Frame at %05lx mode %x\n", (unsigned long)pc, h->mode);
            stop(h, h->mode == 19 ? 0 : 1);
            return;
        }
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

static void enter_irq(Host *h)
{
    uint16_t ss, sp, cs;
    uint32_t flags;
    int ids[] = {UC_X86_REG_CS, UC_X86_REG_SP, UC_X86_REG_EFLAGS, UC_X86_REG_SS};
    void *vals[] = {&cs, &sp, &flags, &ss};
    uc_reg_read_batch(h->cpu, ids, vals, 4);
    uint16_t frame[] = {flags, cs, h->resume - 16 * cs};
    for (int i = 0; i < 3; i++) {
        sp -= 2;
        put(h->mem + addr(ss, sp), frame[i]);
    }
    if (h->irq == 256) {
        /* INT 33h function 0Ch calls a far procedure with the event in
           registers. Build a PUSHA frame for the BIOS return stub. */
        int regs[] = {UC_X86_REG_AX, UC_X86_REG_CX, UC_X86_REG_DX, UC_X86_REG_BX, UC_X86_REG_SP,
                      UC_X86_REG_BP, UC_X86_REG_SI, UC_X86_REG_DI, UC_X86_REG_DS, UC_X86_REG_ES};
        uint16_t old[SDL_arraysize(regs)];
        void *saved[SDL_arraysize(regs)];
        for (size_t i = 0; i < SDL_arraysize(regs); ++i)
            saved[i] = &old[i];
        uc_reg_read_batch(h->cpu, regs, saved, SDL_arraysize(regs));
        for (size_t i = 0; i < SDL_arraysize(regs); ++i) {
            sp -= 2;
            put(h->mem + addr(ss, sp), old[i]);
        }
        old[0] = h->mouse_events;
        old[1] = h->mouse_x;
        old[2] = h->mouse_y;
        old[3] = h->buttons;
        old[6] = h->mouse_dx;
        old[7] = h->mouse_dy;
        uc_reg_write_batch(h->cpu, regs, saved, 4);
        uc_reg_write_batch(h->cpu, regs + 6, saved + 6, 2);
        h->mouse_events = 0;
        sp -= 2;
        put(h->mem + addr(ss, sp), 0xf000);
        sp -= 2;
        put(h->mem + addr(ss, sp), 0x100);
        cs = h->mouse_cs;
        h->resume = addr(cs, h->mouse_ip);
    } else {
        uint8_t *v = h->mem + h->irq * 4;
        cs = word(v + 2);
        h->resume = addr(cs, word(v));
    }
    flags &= ~0x300u;
    uc_reg_write_batch(h->cpu, ids, vals, 3);
    h->irq = 0;
}

static int run(Host *h, const char *dir)
{
    if (!dos_init(&h->dos, dir)) {
        fprintf(stderr,
                "Expected Falcon Gold with game.gld and writable saves in %s.\n"
                "Run nix run .#extract or pass an installed game directory.\n",
                dir);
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
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !SDL_CreateWindowAndRenderer("Falcon 3.0 Gold", 960, 720, SDL_WINDOW_RESIZABLE, &h->window,
                                     &h->renderer))
        goto sdl_error;
    if (!SDL_SetRenderLogicalPresentation(h->renderer, 320, 240,
                                          SDL_LOGICAL_PRESENTATION_LETTERBOX))
        goto sdl_error;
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
    if (h->replay.file && !replay_next(&h->replay, h->renderer))
        return 1;
    h->replay.epoch = h->start_ms = SDL_GetTicks();
    h->period = 65536 * SDL_NS_PER_SECOND / 1193182;
    h->next_tick = SDL_GetTicksNS() + h->period;
    h->resume = addr(entry.cs, entry.ip);
    while (!h->done) {
        e = uc_emu_start(cpu, h->resume, RAM, 0, 0);
        if (h->done)
            return h->result;
        if (e || (!h->irq && !h->fault))
            goto error;
        h->fault = false;
        enter_irq(h);
    }
    return h->result;
error:
    if (cpu) {
        uint16_t cs, ip;
        uc_reg_read(cpu, UC_X86_REG_CS, &cs);
        uc_reg_read(cpu, UC_X86_REG_IP, &ip);
        fprintf(stderr, "Stopped at %04x:%04x: ", cs, ip);
    }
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
    const char *replay = NULL, *trace = NULL;
    const char *usage =
        "Usage: falcon-sdl3 [--replay FILE] [--snapshot MS PNG] [--trace-player FILE] "
        "[GAME_DIRECTORY]\n"
        "Run Falcon 3.0 Gold from a GOG installation (default: local/Falcon Gold).\n"
        "Use --replay to send timed SDL events and --snapshot to save a frame and exit.\n"
        "Use --trace-player to record F-16 draws in a new file for falcon-viewer.\n";
    int i = 1;
    while (i < argc && argv[i][0] == '-') {
        const char *arg = argv[i++];
        if (!strcmp(arg, "--"))
            break;
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
            fputs(usage, stdout);
            return 0;
        }
        if (!strcmp(arg, "--snapshot") && i + 1 < argc) {
            char *end;
            h.snapshot_ms = strtoul(argv[i++], &end, 10);
            if (*end || !h.snapshot_ms || h.snapshot_ms > UINT32_MAX)
                goto invalid;
            h.snapshot = argv[i++];
        } else if (!strcmp(arg, "--replay") && i < argc)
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
    int result = run(&h, i < argc ? argv[i] : "local/Falcon Gold");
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
    ems_close(&h.ems);
    free(h.mem);
    dos_close(&h.dos);
    sound_destroy(&h.sound);
    SDL_DestroyTexture(h.texture);
    SDL_DestroyRenderer(h.renderer);
    SDL_DestroyWindow(h.window);
    SDL_Quit();
    return result;
invalid:
    fputs(usage, stderr);
    return 2;
}
