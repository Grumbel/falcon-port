/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "cpu.h"
#include "dos.h"

uint32_t cpu_interrupt(uc_engine *cpu, uint8_t *mem, unsigned vector, uint32_t resume)
{
    uint16_t ss, sp, cs;
    uint32_t flags;
    int ids[] = {UC_X86_REG_CS, UC_X86_REG_SP, UC_X86_REG_EFLAGS, UC_X86_REG_SS};
    void *vals[] = {&cs, &sp, &flags, &ss};
    uc_reg_read_batch(cpu, ids, vals, 4);
    uint16_t frame[] = {flags, cs, resume - 16 * cs};
    for (int i = 0; i < 3; i++) {
        sp -= 2;
        put(mem + addr(ss, sp), frame[i]);
    }
    uint8_t *v = mem + vector * 4;
    cs = word(v + 2);
    flags &= ~0x300u;
    uc_reg_write_batch(cpu, ids, vals, 3);
    return addr(cs, word(v));
}
