/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "replay.h"
#include <string.h>

SDL_FRect display_box(int width, int height)
{
    int w = SDL_min(width, height * 4 / 3), h = SDL_min(height, width * 3 / 4);
    return (SDL_FRect){(width - w) / 2, (height - h) / 2, w, h};
}

/* Read one input event ahead. Positions in a replay use Falcon pixels,
   independent of the window size and letterboxing. */
bool replay_next(Replay *r, SDL_Window *target)
{
    char line[256];
    SDL_WindowID window = SDL_GetWindowID(target);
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
            int width, height;
            if (!SDL_GetWindowSize(target, &width, &height))
                return false;
            SDL_FRect box = display_box(width, height);
            r->event.motion.x = box.x + (x + 0.5f) * box.w / 320;
            r->event.motion.y = box.y + (y + 0.5f) * box.h / 200;
            return true;
        }
        if (!strcmp(command, "axis")) {
            int value;
            if (sscanf(line, "%*u %*s %63s %d %c", arg, &value, &extra) != 2 ||
                value < SDL_JOYSTICK_AXIS_MIN || value > SDL_JOYSTICK_AXIS_MAX)
                goto invalid;
            SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(arg);
            if (axis == SDL_GAMEPAD_AXIS_INVALID)
                goto invalid;
            r->event.gaxis.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
            r->event.gaxis.axis = axis;
            r->event.gaxis.value = value;
            return true;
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
        } else if (!strncmp(arg, "pad-", 4)) {
            SDL_GamepadButton button = SDL_GetGamepadButtonFromString(arg + 4);
            if (button == SDL_GAMEPAD_BUTTON_INVALID)
                goto invalid;
            r->event.gbutton.type =
                down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
            r->event.gbutton.button = button;
            r->event.gbutton.down = down;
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
