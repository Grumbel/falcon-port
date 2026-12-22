/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "replay.h"
#include <string.h>

/* Read one input event ahead. Positions in a replay use Falcon pixels,
   independent of the window size and letterboxing. */
bool replay_next(Replay *r, SDL_Renderer *renderer)
{
    char line[256];
    SDL_WindowID window = SDL_GetWindowID(SDL_GetRenderWindow(renderer));
    while (fgets(line, sizeof line, r->file)) {
        r->line++;
        char command[16], arg[64], extra;
        unsigned at, x, y;
        if (*line == '#' || *line == '\n')
            continue;
        if (!strncmp(line, "after-open ", 11)) {
            if (*r->wait_open || sscanf(line + 11, "%127s %c", r->wait_open, &extra) != 1)
                goto invalid;
            r->at = 0;
            continue;
        }
        if (sscanf(line, "%u %15s", &at, command) != 2 || at < r->at)
            goto invalid;
        r->at = at;
        SDL_zero(r->event);
        if (!strcmp(command, "move")) {
            if (sscanf(line, "%*u %*s %u %u %c", &x, &y, &extra) != 2 || x >= 320 || y >= 200)
                goto invalid;
            r->event.motion.type = SDL_EVENT_MOUSE_MOTION;
            r->event.motion.windowID = window;
            return SDL_RenderCoordinatesToWindow(renderer, x + 0.5f, (y + 0.5f) * 1.2f,
                                                 &r->event.motion.x, &r->event.motion.y);
        }
        bool down = !strcmp(command, "down");
        if (!down && strcmp(command, "up"))
            goto invalid;
        if (sscanf(line, "%*u %*s %63s %c", arg, &extra) != 1)
            goto invalid;
        if (!strcmp(arg, "mouse1") || !strcmp(arg, "mouse2")) {
            r->event.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            r->event.button.windowID = window;
            r->event.button.button = arg[5] == '1' ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT;
            r->event.button.down = down;
        } else {
            SDL_Scancode sc = SDL_GetScancodeFromName(arg);
            if (!sc)
                goto invalid;
            r->event.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            r->event.key.windowID = window;
            r->event.key.scancode = sc;
            r->event.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
            r->event.key.down = down;
        }
        return true;
    }
    if (*r->wait_open)
        goto invalid;
    if (ferror(r->file))
        return false;
    fclose(r->file);
    r->file = NULL;
    return true;
invalid:
    fprintf(stderr, "Invalid replay at line %u\n", r->line);
    return false;
}
