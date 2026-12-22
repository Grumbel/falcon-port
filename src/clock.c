/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "clock.h"
#include <SDL3/SDL.h>

/* About the speed of a fast 486, and quicker than real time to emulate. */
enum { BLOCK_NS = 250 };

bool clock_virtual;
static uint64_t elapsed;

uint64_t clock_ns(void)
{
    return clock_virtual ? elapsed : SDL_GetTicksNS();
}

uint64_t clock_ms(void)
{
    return clock_ns() / SDL_NS_PER_MS;
}

void clock_step(void)
{
    elapsed += BLOCK_NS;
}
