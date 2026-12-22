/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "joystick.h"
#include <assert.h>

/* Count reads like Falcon does. */
static int measure(Joystick *j, int axis)
{
    joystick_trigger(j);
    int count = 0;
    while (count < 2048 && joystick_read(j) & 1 << axis)
        count++;
    return count;
}

static void axis(Joystick *j, SDL_GamepadAxis axis, int value)
{
    SDL_Event e = {.gaxis = {.type = SDL_EVENT_GAMEPAD_AXIS_MOTION, .axis = axis, .value = value}};
    joystick_event(j, &e);
}

static void button(Joystick *j, SDL_GamepadButton button, bool down)
{
    SDL_Event e = {
        .gbutton = {.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP,
                    .button = button,
                    .down = down}};
    joystick_event(j, &e);
}

int main(void)
{
    Joystick j = {0};
    for (int i = 0; i < 4; i++)
        assert(measure(&j, i) == 2048);

    SDL_Event e = {.type = SDL_EVENT_GAMEPAD_ADDED};
    joystick_event(&j, &e);
    int center = measure(&j, 0);
    for (int i = 0; i < 4; i++)
        assert(measure(&j, i) == center);
    axis(&j, SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MIN);
    axis(&j, SDL_GAMEPAD_AXIS_LEFTY, SDL_JOYSTICK_AXIS_MAX);
    axis(&j, SDL_GAMEPAD_AXIS_RIGHTX, SDL_JOYSTICK_AXIS_MAX);
    assert(measure(&j, 0) > 0 && measure(&j, 0) < center);
    assert(measure(&j, 1) > center && measure(&j, 1) < 2048);
    assert(measure(&j, 2) == measure(&j, 1));

    // The throttle moves with a trigger and stays there.
    axis(&j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    joystick_update(&j, SDL_NS_PER_SECOND / 2);
    int half = measure(&j, 3);
    assert(half < center);
    joystick_update(&j, 10 * SDL_NS_PER_SECOND);
    int full = measure(&j, 3);
    assert(full > 0 && full < half);
    axis(&j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
    joystick_update(&j, 20 * SDL_NS_PER_SECOND);
    assert(measure(&j, 3) == full);

    // Two buttons together would look like the hat.
    assert((joystick_read(&j) & 0xf0) == 0xf0);
    button(&j, SDL_GAMEPAD_BUTTON_SOUTH, true);
    assert((joystick_read(&j) & 0xf0) == 0xe0);
    button(&j, SDL_GAMEPAD_BUTTON_WEST, true);
    assert((joystick_read(&j) & 0xf0) == 0x70);
    button(&j, SDL_GAMEPAD_BUTTON_WEST, false);
    assert((joystick_read(&j) & 0xf0) == 0xe0);
    button(&j, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    assert((joystick_read(&j) & 0xf0) == 0xc0);
    button(&j, SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);

    // Unplugging lets go of everything but the throttle.
    e.type = SDL_EVENT_GAMEPAD_REMOVED;
    joystick_event(&j, &e);
    assert((joystick_read(&j) & 0xf0) == 0xf0);
    assert(measure(&j, 0) == center && measure(&j, 3) == full);
}
