/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The guest sees one clock. It normally follows the wall clock. With
   clock_virtual set it advances by a fixed step per emulated block, so
   replays give the same frames regardless of the speed of the machine. */
extern bool clock_virtual;
uint64_t clock_ns(void);
uint64_t clock_ms(void);
void clock_step(void);
