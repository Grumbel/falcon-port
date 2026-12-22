/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include <SDL3/SDL.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    unsigned line, at;
    uint64_t epoch;
    char wait_open[128];
    SDL_Event event;
} Replay;

bool replay_next(Replay *replay, SDL_Renderer *renderer);
