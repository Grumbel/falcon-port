/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "vga.h"
#include "scene.h"
#include <string.h>

void vga_reset(Vga *v)
{
    memset(v, 0, sizeof *v);
    v->seq[2] = 15;
    v->seq[4] = 14;
    v->gc[5] = 0x40;
    v->gc[6] = 5;
    v->gc[8] = 255;
    v->crtc[7] = 0x1f;
    v->crtc[9] = 0x41;
    v->crtc[0x12] = 0x8f;
    v->crtc[0x13] = 40;
    v->crtc[0x14] = 0x40;
    v->crtc[0x17] = 0xa3;
}

/* Mode 13h starts chained. VGRAPH unchains the four planes and uses
   the VGA read latches to copy pixels between display pages. */
static uint64_t read_vram(uc_engine *cpu, uint64_t offset, unsigned size, void *user)
{
    (void)cpu;
    Vga *v = user;
    uint64_t result = 0;
    for (unsigned i = 0; i < size; i++, offset++) {
        uint16_t pos = offset;
        unsigned index = v->gc[4] & 3;
        if (v->seq[4] & 8) {
            index = pos & 3;
            pos >>= 2;
        }
        for (int p = 0; p < 4; p++) {
            v->latch[p] = v->plane[p][pos];
            v->latch_mark[p] = v->mark[p][pos];
        }
        result |= (uint64_t)v->latch[index] << (8 * i);
    }
    return result;
}
static void write_vram(uc_engine *cpu, uint64_t offset, unsigned size, uint64_t value, void *user)
{
    (void)cpu;
    Vga *v = user;
    unsigned mode = v->gc[5] & 3;
    for (unsigned i = 0; i < size; i++, offset++, value >>= 8) {
        uint16_t pos = offset;
        unsigned planes = v->seq[2];
        if (v->seq[4] & 8) {
            planes &= 1u << (pos & 3);
            pos >>= 2;
        }
        uint8_t byte = value;
        unsigned shift = v->gc[3] & 7;
        uint8_t rotated = byte >> shift | byte << (8 - shift);
        for (unsigned p = 0; p < 4; p++) {
            unsigned bit = 1 << p;
            if (!(planes & bit))
                continue;
            uint8_t data = rotated, old = v->latch[p], mask = v->gc[8];
            if (mode == 1) {
                v->plane[p][pos] = old;
                v->mark[p][pos] = v->latch_mark[p];
                continue;
            }
            if (mode == 2)
                data = byte & bit ? 255 : 0;
            else if (mode == 3 || (v->gc[1] & bit))
                data = v->gc[0] & bit ? 255 : 0;
            if (mode == 3)
                mask &= rotated;
            switch ((v->gc[3] >> 3) & 3) {
            case 1:
                data &= old;
                break;
            case 2:
                data |= old;
                break;
            case 3:
                data ^= old;
                break;
            }
            v->plane[p][pos] = (data & mask) | (old & ~mask);
            // Symbols belong to whatever they cover, unless it is the world.
            if (!mask)
                v->mark[p][pos] = v->latch_mark[p];
            else if (v->tag != SCENE_HUD || v->mark[p][pos])
                v->mark[p][pos] = v->tag;
        }
    }
}

uc_err vga_map(Vga *v, uc_engine *cpu)
{
    return uc_mmio_map(cpu, 0xa0000, 65536, read_vram, v, write_vram, v);
}

uint8_t vga_in(Vga *v, unsigned port)
{
    switch (port) {
    case 0x3c4:
        return v->index[0];
    case 0x3c5:
        return v->seq[v->index[0]];
    case 0x3ce:
        return v->index[1];
    case 0x3cf:
        return v->gc[v->index[1]];
    case 0x3d4:
        return v->index[2];
    case 0x3d5:
        return v->crtc[v->index[2]];
    case 0x3c9: {
        uint8_t b = v->dac[v->dac_read];
        v->dac_read = (v->dac_read + 1) % 768;
        return b;
    }
    default:
        return 0;
    }
}
void vga_out(Vga *v, unsigned port, uint8_t value)
{
    switch (port) {
    case 0x3c4:
        v->index[0] = value;
        break;
    case 0x3c5:
        v->seq[v->index[0]] = value;
        break;
    case 0x3ce:
        v->index[1] = value;
        break;
    case 0x3cf:
        v->gc[v->index[1]] = value;
        break;
    case 0x3d4:
        v->index[2] = value;
        break;
    case 0x3d5:
        v->crtc[v->index[2]] = value;
        break;
    case 0x3c8:
        v->dac_write = value * 3;
        break;
    case 0x3c7:
        v->dac_read = value * 3;
        break;
    case 0x3c9:
        v->dac[v->dac_write] = value & 63;
        v->dac_write = (v->dac_write + 1) % 768;
        break;
    }
}

int vga_height(const Vga *v)
{
    /* Vertical Display End is inclusive. Bits 8 and 9 live in Overflow.
       Mode 13h repeats each row twice across 400 visible scanlines.
       Falcon clears Maximum Scan Line's low bits for the opening logo. */
    int last = v->crtc[0x12] | ((v->crtc[7] & 0x02) << 7) | ((v->crtc[7] & 0x40) << 3);
    int repeat = 1 + (v->crtc[9] & 0x1f);
    if (v->crtc[9] & 0x80)
        repeat *= 2;
    return last / repeat + 1;
}

void vga_read(const Vga *v, VgaPage *page)
{
    uint8_t *pixels = page->pixels, *marks = page->marks;
    uint16_t row = (v->crtc[12] << 8) | v->crtc[13];
    int height = page->height = vga_height(v);
    memcpy(page->dac, v->dac, sizeof page->dac);
    for (int y = 0; y < height; y++, row += 2 * v->crtc[0x13])
        for (int x = 0; x < VGA_WIDTH; x++) {
            uint16_t pos = row + x / 4;
            *pixels++ = v->plane[x & 3][pos];
            *marks++ = v->mark[x & 3][pos];
        }
}

void vga_render(const Vga *v, uint32_t *pixels, int stride)
{
    uint32_t palette[256];
    for (int i = 0; i < 256; i++) {
        const uint8_t *p = v->dac + i * 3;
        palette[i] =
            0xff000000 | (p[0] * 255u / 63 << 16) | (p[1] * 255u / 63 << 8) | p[2] * 255u / 63;
    }
    uint16_t row = (v->crtc[12] << 8) | v->crtc[13];
    int height = vga_height(v);
    for (int y = 0; y < height; y++, row += 2 * v->crtc[0x13])
        for (int x = 0; x < VGA_WIDTH; x++)
            pixels[y * stride + x] = palette[v->plane[x & 3][(uint16_t)(row + x / 4)]];
}
