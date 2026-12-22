/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include <SDL3/SDL.h>

/* A CH FlightStick Pro with rudder pedals on the game port, driven by a
   gamepad. */
typedef struct {
    bool present; // Stays plugged in once a gamepad was seen
    int16_t axes[SDL_GAMEPAD_AXIS_COUNT];
    uint8_t held, button; // Bits 4 to 7 as on the port, and the latest one
    uint8_t hat;
    float throttle; // From -1 for full to 1 for idle
    uint64_t updated;
    unsigned reads; // Since the axes were triggered
} Joystick;

void joystick_event(Joystick *joystick, const SDL_Event *event);
/* The triggers move the throttle, which stays where they leave it. */
void joystick_update(Joystick *joystick, uint64_t now);
void joystick_trigger(Joystick *joystick);
uint8_t joystick_read(Joystick *joystick);
