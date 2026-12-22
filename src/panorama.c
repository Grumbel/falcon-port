/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "panorama.h"
#include "cpu.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    CODE = 0x177c0,
    WORK = 0x731e0,
    ANGLES = WORK + 0x3884, // Heading, pitch and roll, 0x4000 per turn
    WORLD = WORK + 0x3820,  // World to camera rotation, Q15
    CHUNK = 256,
    MAX_BLOCKS = 4000000,
    BUFFERS = 3,
};

/* The guest rejects a mesh outside |x|, |y| <= z / 2. Squeezing the view
   by these factors covers more than 45 degrees to both sides and almost
   everything above and below. */
static const float WIDEN_X = 4, WIDEN_Y = 16;

static const int registers[] = {UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX,    UC_X86_REG_DX,
                                UC_X86_REG_SI, UC_X86_REG_DI, UC_X86_REG_BP,    UC_X86_REG_SP,
                                UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES,    UC_X86_REG_SS,
                                UC_X86_REG_FS, UC_X86_REG_GS, UC_X86_REG_EFLAGS};
enum { REGISTERS = sizeof registers / sizeof *registers };

typedef struct {
    PanoramaCapture *owner;
    unsigned face;
    SDL_Thread *thread;
    uc_engine *cpu;
    uint8_t *mem;
    Ems ems;
    uint8_t tag; // Pixels are discarded.
    SceneCapture capture;
    unsigned blocks;
    uint32_t resume;
    bool fault, done, failed;
} Worker;

struct PanoramaCapture {
    SDL_Mutex *lock;
    SDL_Condition *start, *finish;
    // Written by the owner while no worker is busy
    uint8_t *mem;
    Ems ems;
    uint32_t regs[REGISTERS], pc;
    unsigned job, busy;
    bool quit, failed;
    Panorama panorama[BUFFERS];
    Scene *scenes[BUFFERS];
    unsigned writing, ready, reading; // Distinct buffers
    bool fresh;                       // ready is newer than reading
    Worker workers[PANORAMA_FACES];
};

static void read_matrix(const uint8_t *mem, float out[3][3])
{
    for (int i = 0; i < 9; ++i)
        out[i / 3][i % 3] = (int16_t)word(mem + WORLD + 2 * i) / 32767.f;
}

static void block(uc_engine *cpu, uint64_t pc, uint32_t size, void *user)
{
    Worker *w = user;
    (void)size;
    if (pc == CODE + 0x3195 || ++w->blocks > MAX_BLOCKS) {
        // The world is complete, next come the borders of the viewport.
        w->done = true;
        w->failed = pc != CODE + 0x3195;
        uc_emu_stop(cpu);
        return;
    }
    if (pc == CODE + 0x3b55) {
        for (int i = 0; i < 3; ++i) {
            uint8_t *row = w->mem + WORLD + 6 * i;
            put(row, (int16_t)word(row) / (int)WIDEN_X);
            put(row + 2, (int16_t)word(row + 2) / (int)WIDEN_Y);
        }
    }
    scene_block(&w->capture, cpu, w->mem, pc);
}

static void interrupt(uc_engine *cpu, uint32_t vector, void *user)
{
    Worker *w = user;
    if (vector == 0) { // Overflow in a projection, see main.c
        uint16_t cs, ip;
        uc_reg_read(cpu, UC_X86_REG_CS, &cs);
        uc_reg_read(cpu, UC_X86_REG_IP, &ip);
        w->resume = addr(cs, ip);
        w->fault = true;
        uc_emu_stop(cpu);
        return;
    }
    Regs r = {0};
    const int ids[] = {UC_X86_REG_AX, UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DX};
    void *values[] = {&r.ax, &r.bx, &r.cx, &r.dx};
    uc_reg_read_batch(cpu, (int *)ids, values, 4);
    unsigned fn = r.ax >> 8;
    // Bank switching only. Anything else has effects beyond this machine.
    if (vector != 0x67 || fn < 0x40 || fn == 0x43 || fn == 0x45 || !ems_int(&w->ems, w->mem, &r)) {
        w->failed = w->done = true;
        uc_emu_stop(cpu);
        return;
    }
    uc_reg_write_batch(cpu, (int *)ids, values, 4);
}

/* Bring the memory in line with the original. Only touch what differs so
   the translated code stays valid. */
static void copy_memory(Worker *w, const uint8_t *from)
{
    uint8_t *to = w->mem;
    for (unsigned i = 0; i < RAM; i += CHUNK)
        if (memcmp(to + i, from + i, CHUNK)) {
            memcpy(to + i, from + i, CHUNK);
            uc_ctl_remove_cache(w->cpu, (uint64_t)i, (uint64_t)i + CHUNK);
        }
}

static bool copy_ems(Ems *to, const Ems *from)
{
    to->used = from->used;
    memset(to->mapped, 0, sizeof to->mapped);
    for (int i = 0; i < 32; ++i) {
        if (to->size[i] != from->size[i] || !to->handle[i] != !from->handle[i]) {
            free(to->handle[i]);
            to->size[i] = 0;
            to->handle[i] = from->size[i] ? malloc(from->size[i] * EMS_PAGE) : NULL;
            if (from->size[i] && !to->handle[i])
                return false;
            to->size[i] = from->size[i];
        }
        if (!from->size[i])
            continue;
        memcpy(to->handle[i], from->handle[i], from->size[i] * EMS_PAGE);
        for (int slot = 0; slot < 4; ++slot)
            if (from->mapped[slot] >= from->handle[i] &&
                from->mapped[slot] < from->handle[i] + from->size[i] * EMS_PAGE)
                to->mapped[slot] = to->handle[i] + (from->mapped[slot] - from->handle[i]);
    }
    return true;
}

static void draw(Worker *w)
{
    PanoramaCapture *p = w->owner;
    copy_memory(w, p->mem);
    w->blocks = 0;
    w->done = w->fault = w->failed = false;
    if (!copy_ems(&w->ems, &p->ems)) {
        w->failed = true;
        return;
    }
    put(w->mem + ANGLES, w->face * 0x1000);
    put(w->mem + ANGLES + 2, 0);
    put(w->mem + ANGLES + 4, 0);
    void *values[REGISTERS];
    for (int i = 0; i < REGISTERS; ++i)
        values[i] = &p->regs[i];
    uc_reg_write_batch(w->cpu, (int *)registers, values, REGISTERS);
    Scene *scene = &w->capture.history[w->capture.current];
    uint8_t id = scene->id;
    w->capture.end = 0;
    scene_flip(&w->capture);
    uint32_t pc = p->pc;
    while (!w->done) {
        uc_err e = uc_emu_start(w->cpu, pc, RAM, 0, 0);
        if (w->done)
            break;
        if (e || !w->fault) {
            w->failed = true;
            break;
        }
        w->fault = false;
        pc = cpu_interrupt(w->cpu, w->mem, 0, w->resume);
    }
    scene = &w->capture.history[w->capture.current];
    w->failed |= scene->id == id;
}

static int work(void *user)
{
    Worker *w = user;
    PanoramaCapture *p = w->owner;
    unsigned job = 0;
    SDL_LockMutex(p->lock);
    for (;;) {
        while (!p->quit && p->job == job)
            SDL_WaitCondition(p->start, p->lock);
        if (p->quit)
            break;
        job = p->job;
        SDL_UnlockMutex(p->lock);
        draw(w);
        const Scene *from = &w->capture.history[w->capture.current];
        Scene *to = &p->scenes[p->writing][w->face];
        memcpy(to, from, offsetof(Scene, commands));
        memcpy(to->commands, from->commands, from->command_count * sizeof *from->commands);
        memcpy(to->points, from->points, from->point_count * sizeof *from->points);
        memcpy(to->sprites, from->sprites, from->sprite_count * sizeof *from->sprites);
        memcpy(to->texels, from->texels, from->texel_count);
        SDL_LockMutex(p->lock);
        p->failed |= w->failed;
        if (!--p->busy)
            SDL_SignalCondition(p->finish);
    }
    SDL_UnlockMutex(p->lock);
    return 0;
}

PanoramaCapture *panorama_create(void)
{
    PanoramaCapture *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->lock = SDL_CreateMutex();
    p->start = SDL_CreateCondition();
    p->finish = SDL_CreateCondition();
    p->mem = aligned_alloc(4096, RAM);
    p->ready = 1;
    p->reading = 2;
    if (!p->lock || !p->start || !p->finish || !p->mem)
        goto error;
    for (int i = 0; i < BUFFERS; ++i) {
        p->scenes[i] = calloc(PANORAMA_FACES, sizeof(Scene));
        if (!p->scenes[i])
            goto error;
        for (int j = 0; j < PANORAMA_FACES; ++j)
            p->panorama[i].scene[j] = &p->scenes[i][j];
    }
    for (unsigned i = 0; i < PANORAMA_FACES; ++i) {
        Worker *w = &p->workers[i];
        w->owner = p;
        w->face = i;
        w->mem = aligned_alloc(4096, RAM);
        if (!w->mem)
            goto error;
        memset(w->mem, 0, RAM);
        scene_init(&w->capture, &w->tag);
        w->capture.checked = w->capture.supported = true; // By the original
        w->capture.widen_x = WIDEN_X;
        w->capture.widen_y = WIDEN_Y;
        uc_hook hook;
        if (uc_open(UC_ARCH_X86, UC_MODE_16, &w->cpu) ||
            uc_mem_map_ptr(w->cpu, 0, RAM, UC_PROT_ALL, w->mem) ||
            uc_hook_add(w->cpu, &hook, UC_HOOK_BLOCK, block, w, 1, 0) ||
            uc_hook_add(w->cpu, &hook, UC_HOOK_INTR, interrupt, w, 1, 0) ||
            !(w->thread = SDL_CreateThread(work, "panorama", w)))
            goto error;
    }
    return p;
error:
    panorama_destroy(p);
    return NULL;
}

void panorama_destroy(PanoramaCapture *p)
{
    if (!p)
        return;
    SDL_LockMutex(p->lock);
    p->quit = true;
    SDL_BroadcastCondition(p->start);
    SDL_UnlockMutex(p->lock);
    for (int i = 0; i < PANORAMA_FACES; ++i) {
        Worker *w = &p->workers[i];
        SDL_WaitThread(w->thread, NULL);
        if (w->cpu)
            uc_close(w->cpu);
        ems_close(&w->ems);
        free(w->mem);
    }
    for (int i = 0; i < BUFFERS; ++i)
        free(p->scenes[i]);
    ems_close(&p->ems);
    free(p->mem);
    SDL_DestroyCondition(p->start);
    SDL_DestroyCondition(p->finish);
    SDL_DestroyMutex(p->lock);
    free(p);
}

void panorama_block(PanoramaCapture *p, uc_engine *cpu, const uint8_t *m, const Ems *ems,
                    uint32_t pc, uint8_t next_id)
{
    if (pc == CODE + 0x3b55 && next_id && p->panorama[p->writing].id == next_id) {
        // Straight after the matrix is set up. Workers only write to face.
        read_matrix(m, p->panorama[p->writing].camera);
        return;
    }
    if (pc != CODE + 0x3b4b)
        return;
    // Inside 177c:3b30 with ES and DS on the stack. Leave out other callers.
    uint16_t ss, sp;
    uc_reg_read(cpu, UC_X86_REG_SS, &ss);
    uc_reg_read(cpu, UC_X86_REG_SP, &sp);
    if (word(m + addr(ss, sp + 6)) != 0x2774)
        return;
    SDL_LockMutex(p->lock);
    bool idle = !p->busy;
    SDL_UnlockMutex(p->lock);
    if (!idle)
        return;
    memcpy(p->mem, m, RAM);
    if (!copy_ems(&p->ems, ems))
        return;
    // Skip rasterization, the capture precedes it.
    p->mem[CODE + 0x069b] = p->mem[CODE + 0x1066] = 0xc3; // RET
    p->mem[CODE + 0xa257] = p->mem[CODE + 0x1f01] = 0xc3;
    p->mem[CODE + 0x7389] = p->mem[CODE + 0x7618] = 0xcb; // RETF
    p->mem[CODE + 0x97d3] = 0xeb;                         // JMP 980c
    p->mem[CODE + 0x97d4] = 0x980c - 0x97d5;
    // The ground still has to tell what is visible, objects depend on it.
    p->mem[CODE + 0x88d1] = 0xeb; // JMP 88d7
    p->mem[CODE + 0x88d2] = 0x88d7 - 0x88d3;
    memset(p->mem + CODE + 0x8900, 0x90, 3); // NOP instead of CALL 0118
    void *values[REGISTERS];
    memset(p->regs, 0, sizeof p->regs);
    for (int i = 0; i < REGISTERS; ++i)
        values[i] = &p->regs[i];
    uc_reg_read_batch(cpu, (int *)registers, values, REGISTERS);
    p->pc = pc;
    p->panorama[p->writing].id = next_id;
    SDL_LockMutex(p->lock);
    p->failed = false;
    p->busy = PANORAMA_FACES;
    ++p->job;
    SDL_BroadcastCondition(p->start);
    SDL_UnlockMutex(p->lock);
}

void panorama_show(PanoramaCapture *p, uint8_t id)
{
    SDL_LockMutex(p->lock);
    if (id && p->panorama[p->writing].id == id) {
        while (p->busy)
            SDL_WaitCondition(p->finish, p->lock);
        if (!p->failed) {
            unsigned next = p->ready;
            p->ready = p->writing;
            p->writing = next;
            p->panorama[next].id = 0;
            p->fresh = true;
        }
    }
    SDL_UnlockMutex(p->lock);
}

const Panorama *panorama_acquire(PanoramaCapture *p, uint8_t id)
{
    SDL_LockMutex(p->lock);
    if (p->fresh && id && p->panorama[p->ready].id == id) {
        unsigned next = p->reading;
        p->reading = p->ready;
        p->ready = next;
        p->fresh = false;
    }
    const Panorama *result = &p->panorama[p->reading];
    SDL_UnlockMutex(p->lock);
    return id && result->id == id ? result : NULL;
}
