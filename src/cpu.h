/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <unicorn/unicorn.h>

/* Real mode interrupt through the vector table. Returns the linear
   address of the handler, which later returns to the one given. */
uint32_t cpu_interrupt(uc_engine *cpu, uint8_t *mem, unsigned vector, uint32_t resume);
