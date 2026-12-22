/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include "dos.h"
#include <SDL3/SDL.h>

/* Takes the game from its intro into a Red Flag mission. It watches which
   screen the guest waits in and answers like a player with keys and clicks.
   See docs/missions.md. */
typedef struct {
    char name[13];   // Upper case with .RFM. Empty when there is nothing to do
    char list[9];    // The same without the suffix
    bool menu;       // The intro is over
    bool loaded;     // The game has read the mission
    bool movie;      // On the way to the cockpit
    bool flying;     // The flight is loading
    int answered;    // Last step taken
    uint64_t now;    // Time of the last call, in milliseconds
    uint64_t repeat; // When to try the step again
    struct {
        uint64_t ms;
        SDL_Event event;
    } queue[3];
    unsigned read, count;
} Mission;

/* Accepts lesson1 and LESSON1.RFM. */
bool mission_init(Mission *m, const char *name);
static inline bool mission_active(const Mission *m)
{
    return *m->name;
}
/* The guest opened a file. */
void mission_opened(Mission *m, const char *name);
/* The next input event that is due, if any. */
bool mission_next(Mission *m, uc_engine *cpu, uint8_t *mem, uint64_t ms, SDL_Window *window,
                  SDL_Event *event);
