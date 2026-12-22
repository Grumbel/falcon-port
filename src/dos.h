/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <unicorn/unicorn.h>

enum { PSP = 0x800, END_SEG = 0xa000, RAM = 0x110000, HANDLES = 64, EMM_DEVICE = HANDLES };

typedef struct {
    uint16_t ax, bx, cx, dx, ds, es, si, di, cs, ip;
    uint32_t flags;
} Regs;

typedef struct {
    int root, save;
    uint8_t *cd;
    size_t cd_size;
    FILE *file[HANDLES];
    bool writable[HANDLES];
    bool executable[HANDLES];
    char copy_on_write[HANDLES][128];
    uint32_t dta;
    uint16_t blocks[END_SEG];
    char (*found)[13]; // Sorted names of the current search
    size_t found_count, found_next;
    char opened[128]; // Successful INT 21h/3Dh in the current call
    bool trace;
} Dos;

static inline unsigned addr(uint16_t seg, uint16_t off)
{
    return seg * 16u + off;
}
static inline uint16_t word(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}
static inline void put(uint8_t *p, uint16_t n)
{
    p[0] = n;
    p[1] = n >> 8;
}

/* Writes go to a directory named saves, by default falcon-saves in the game. */
bool dos_init(Dos *d, const char *path, const char *saves);
void dos_close(Dos *d);
/* A file at the root of drive C, saved or original. */
bool dos_exists(const Dos *d, const char *name);
bool dos_int(Dos *d, uc_engine *cpu, uint8_t *mem, Regs *r);
