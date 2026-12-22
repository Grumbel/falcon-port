/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include <unicorn/unicorn.h>
#include <stdint.h>

enum { VGA_WIDTH = 320 };

typedef struct {
    uint8_t plane[4][65536], latch[4];
    uint8_t seq[256], gc[256], crtc[256], index[3];
    uint8_t dac[768];
    unsigned dac_write, dac_read;
} Vga;
uc_err vga_map(Vga *v, uc_engine *cpu);
void vga_reset(Vga *v);
uint8_t vga_in(Vga *v, unsigned port);
void vga_out(Vga *v, unsigned port, uint8_t value);
int vga_height(const Vga *v);
void vga_render(const Vga *v, uint32_t *pixels, int stride);
