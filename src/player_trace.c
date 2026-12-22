/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "player_trace.h"
#include "dos.h"

#include <string.h>

// FALCONCD.EXE at the host's normal MZ load address. These are basic
// block boundaries in the resident renderer. Never patch guest code.
enum { CODE = 0x177c0, WORK = 0x731e0, MODELS = WORK + 0x3052, POINTS = WORK + 0x441e };

static uint16_t reg(uc_engine *cpu, int id)
{
    uint16_t value = 0;
    uc_reg_read(cpu, id, &value);
    return value;
}

// Observe the output of the clipper before line sorting or polygon
// subdivision. Keep the payload cursor so even coincident edges can
// be distinguished, including individual segments of a strip.
static void packet(PlayerTrace *t, const uint8_t *m, unsigned n)
{
    if (!t->source)
        return; // Resumed at the same block after an interrupt.
    if (n < 2 || n > 50 || t->used + 3 + n * 2 > sizeof(t->packets) / sizeof(*t->packets)) {
        fprintf(stderr, "Invalid or oversized player draw %u\n", t->draws);
        t->failed = true;
        t->segment = 0;
        return;
    }
    const uint8_t *p = m + WORK + word(m + CODE + 0x82ae);
    t->packets[t->used++] = t->source;
    t->packets[t->used++] = m[CODE + 0x6a] | (m[CODE + 0x6c] << 8);
    t->packets[t->used++] = n;
    for (unsigned i = 0; i < n; ++i, p += 16) {
        t->packets[t->used++] = word(p + 8);
        t->packets[t->used++] = word(p + 10);
    }
    t->source = 0;
    t->pending = n > 2;
}

// The fill call receives a pair of X coordinates per scanline. At this
// point the guest has already subdivided any curved quadrilaterals.
static void capture_spans(PlayerTrace *t, const uint8_t *m)
{
    unsigned top = word(m + CODE + 0x3e), rows = word(m + CODE + 0x40);
    if (!rows || top + rows > 200 ||
        t->used + 2 + 2 * rows > sizeof(t->packets) / sizeof(*t->packets)) {
        t->failed = true;
        t->segment = 0;
        return;
    }
    t->packets[t->used++] = top;
    t->packets[t->used++] = rows;
    const uint8_t *edges = m + WORK + 0xb9a + 4 * top;
    for (unsigned j = 0; j < 2 * rows; ++j)
        t->packets[t->used++] = word(edges + j * 2);
    t->pending = false;
}

static void record(PlayerTrace *t, const uint8_t *m, const uint8_t dac[768])
{
    const uint8_t *code = m + CODE;
    unsigned desc = word(code + 0x56);
    unsigned n = word(m + addr(t->segment, desc));
    unsigned map = addr(word(code + 0x2b52), word(code + 0x2b50));
    if (map > RAM - 256 || !n || (t->directional && n < 4) || n > 512 || t->count > 512) {
        t->failed = true;
        return;
    }

    // Emit only completed draws. A snapshot can stop mid-way through one.
    FILE *f = t->file;
    fprintf(f, "F3D2 %04x %04x %04x %04x %04x %04x %04x %04x %04x %04x %04x", t->range, t->detail,
            t->gear, t->row, desc, t->directional ? word(code + 0x9099) : 0, word(code + 0x1a) - 2,
            word(code + 0x9766), word(code + 0x9773), word(code + 0x977c), word(code + 0x9786));
    for (unsigned i = 0; i < 12; ++i)
        fprintf(f, " %04x", word(m + WORK + 0x3850 + i * 2));
    fprintf(f, " %04x", n);
    for (unsigned i = 0; i < n; ++i) {
        const uint8_t *p = m + POINTS + 16 * i;
        // The helper vectors and clipped vertices leave stale data in
        // the unused fields of each 16-byte scratch entry.
        unsigned fields = t->directional && i < 4 ? 3 : (word(p + 6) & 31) ? 4 : 6;
        fputc(' ', f);
        for (unsigned j = 0; j < fields; ++j)
            fprintf(f, "%04x", word(p + j * 2));
    }
    fprintf(f, " %04x", t->count);
    for (unsigned i = 0; i < t->count; ++i)
        fprintf(f, " %04x", t->groups[i]);
    for (unsigned i = 0; i < 256; ++i)
        fprintf(f, " %02x%02x%02x%02x", m[map + i], dac[3 * i], dac[3 * i + 1], dac[3 * i + 2]);
    fprintf(f, " %04x ", code[0x79]);
    const uint8_t *pattern = m + WORK + word(code + 0x50);
    for (unsigned i = 0; i < 8; ++i)
        fprintf(f, "%02x", pattern[i]);
    fprintf(f, " %04x", t->used);
    for (unsigned i = 0; i < t->used; ++i)
        fprintf(f, "%04x", t->packets[i]);
    fputc('\n', f);
    ++t->draws;
}

void player_trace_block(PlayerTrace *t, uc_engine *cpu, const uint8_t *m, const uint8_t dac[768],
                        uint32_t pc)
{
    // A polygon without its span table would shift every subsequent
    // packet. Fail the capture if the guest bypassed the fill routine.
    if (t->segment && t->pending &&
        (pc == CODE + 0xa0ce || pc == CODE + 0x9f1a || pc == CODE + 0x90fb)) {
        fprintf(stderr, "Missing polygon spans in player draw %u\n", t->draws);
        t->failed = true;
        t->segment = 0;
        return;
    }
    if (pc == CODE + 0x1de8) {
        t->segment = 0;
        unsigned seg = word(m + MODELS + 2);
        // Slot zero in FALCOBJ.BIN. Check both the instance and the
        // selected segment since other models can reuse the same offsets.
        static const uint8_t header[] = {18, 0x80, 'F', '1', '6', ' ', ' ', ' ', ' ', 0};
        if (word(m + MODELS) != 0xca || !seg || seg >= END_SEG || reg(cpu, UC_X86_REG_ES) != seg ||
            memcmp(m + addr(seg, 0xca), header, sizeof(header)))
            return;
        unsigned instance = addr(reg(cpu, UC_X86_REG_DS), reg(cpu, UC_X86_REG_DI));
        if (instance > RAM - 0x2c)
            return;
        const uint8_t *obj = m + instance;
        if (word(obj + 0x22) != 0 || !(word(obj + 0x24) & 0x10))
            return;
        t->row = reg(cpu, UC_X86_REG_SI);
        const uint8_t *row = m + addr(seg, t->row);
        if (word(row + 2) & 0xc000)
            return; // Hidden or reduced to a dot.
        unsigned type = word(row + 6);
        if (type != 0 && type != 0x18 && type != 4)
            return;
        t->segment = seg;
        t->range = reg(cpu, UC_X86_REG_AX);
        t->directional = type != 4;
        t->gear = word(obj + 0x2a);
        t->detail = word(m + CODE + 0x5dd9);
        t->count = t->source = t->used = 0;
        t->pending = false;
    } else if (t->segment && pc == CODE + 0xf5b && t->pending) {
        capture_spans(t, m);
    } else if (t->segment && (pc == CODE + 0xa0ce || pc == CODE + 0x9f1a)) {
        t->source = reg(cpu, UC_X86_REG_SI);
    } else if (t->segment && pc == CODE + 0xa257) {
        packet(t, m, reg(cpu, UC_X86_REG_CX));
    } else if (t->segment && pc == CODE + 0x97d3) {
        packet(t, m, 2);
    } else if (pc == CODE + 0x90b1 || pc == CODE + 0x90e5) {
        t->segment = 0; // Rejected by the aggregate clip mask.
    } else if (t->segment && pc == CODE + 0x90fe) {
        // An IRQ can suspend and resume the same block before LODSW
        // advances SI. Count each list position exactly once.
        unsigned cursor = reg(cpu, UC_X86_REG_SI);
        if (t->count && cursor == t->cursor)
            return;
        t->cursor = cursor;
        if (t->count < 512)
            t->groups[t->count] = reg(cpu, UC_X86_REG_AX);
        ++t->count;
    } else if (t->segment && pc == CODE + 0x90fb) {
        if (reg(cpu, UC_X86_REG_DS) == t->segment && word(m + CODE + 0x52) == t->segment)
            record(t, m, dac);
        t->segment = 0;
    }
}
