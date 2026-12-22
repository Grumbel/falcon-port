/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "joystick.h"

/* Falcon measures an axis by the number of port reads until its bit
   drops, and gives up after 2048. Counting reads instead of time gives
   it the same position every time. */
enum { AXIS_CENTER = 300, AXIS_RANGE = 280 };

static const float throttle_seconds = 2; // From idle to full
static const int trigger_slack = 2000;

/* The stick reports its hat as combinations of buttons, so it can only
   send one button at a time. */
static uint8_t hat_code(SDL_GamepadButton button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return 0xf0;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return 0xb0;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return 0x70;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return 0x30;
    default:
        return 0;
    }
}

static uint8_t button_bit(SDL_GamepadButton button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return 0x10;
    case SDL_GAMEPAD_BUTTON_EAST:
        return 0x20;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return 0x40;
    case SDL_GAMEPAD_BUTTON_WEST:
        return 0x80;
    default:
        return 0;
    }
}

void joystick_event(Joystick *j, const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        SDL_zeroa(j->axes);
        j->held = j->button = j->hat = 0;
        return;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e->gaxis.axis < SDL_GAMEPAD_AXIS_COUNT)
            j->axes[e->gaxis.axis] = e->gaxis.value;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        uint8_t hat = hat_code(e->gbutton.button), bit = button_bit(e->gbutton.button);
        if (e->gbutton.down) {
            j->held |= bit;
            if (bit)
                j->button = bit;
            if (hat)
                j->hat = hat;
        } else {
            j->held &= ~bit;
            if (bit && j->button == bit)
                j->button = j->held & -j->held;
            if (hat && j->hat == hat)
                j->hat = 0;
        }
        break;
    }
    default:
        return;
    }
    j->present = true;
}

void joystick_update(Joystick *j, uint64_t now)
{
    int pull = j->axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] - j->axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER];
    if (SDL_abs(pull) > trigger_slack) {
        float seconds = (float)(now - j->updated) / SDL_NS_PER_SECOND;
        j->throttle += seconds * 2 / throttle_seconds * pull / SDL_JOYSTICK_AXIS_MAX;
        j->throttle = SDL_clamp(j->throttle, -1.f, 1.f);
    }
    j->updated = now;
}

void joystick_trigger(Joystick *j)
{
    j->reads = 0;
}

uint8_t joystick_read(Joystick *j)
{
    if (!j->present)
        return 0xff; // Nothing ever discharges the axes.
    const float positions[] = {
        j->axes[SDL_GAMEPAD_AXIS_LEFTX] / 32768.f,
        j->axes[SDL_GAMEPAD_AXIS_LEFTY] / 32768.f,
        j->axes[SDL_GAMEPAD_AXIS_RIGHTX] / 32768.f, // Pedals
        j->throttle,
    };
    uint8_t value = ~(j->hat ? j->hat : j->button) & 0xf0;
    if (j->reads <= AXIS_CENTER + AXIS_RANGE)
        j->reads++;
    for (int i = 0; i < 4; i++)
        if (j->reads < AXIS_CENTER + (int)(positions[i] * AXIS_RANGE))
            value |= 1 << i;
    return value;
}
