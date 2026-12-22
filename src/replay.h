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

/* The 4:3 picture inside a window. */
SDL_FRect display_box(int width, int height);
/* Input for the game at a position in Falcon pixels. */
SDL_Event event_move(SDL_Window *window, unsigned x, unsigned y);
SDL_Event event_button(SDL_Window *window, uint8_t button, bool down);
SDL_Event event_key(SDL_Window *window, SDL_Scancode key, bool down);
bool replay_next(Replay *replay, SDL_Window *window);
