/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <SDL3/SDL.h>
#include <stdbool.h>

typedef struct Vr Vr;

/* Draws one eye into the bound framebuffer and viewport. The matrix
   takes the seat's space to clip space. Its origin is the one of
   the runtime until vr_recenter, X points right, Y down, Z ahead, in meters. */
typedef void (*VrDraw)(void *user, const float clip_from_seat[16]);

typedef enum { VR_LOST, VR_IDLE, VR_HIDDEN, VR_FRAME } VrResult;

/* OpenXR session on the current OpenGL context, or null with an SDL error. */
Vr *vr_create(SDL_Window *window);
void vr_destroy(Vr *vr);
/* Paced by the headset, except for VR_IDLE. Only VR_FRAME has drawn. */
VrResult vr_frame(Vr *vr, VrDraw draw, void *user);
/* Makes the current head position and heading the seat. */
void vr_recenter(Vr *vr);
/* Copies the left eye to the window. */
void vr_mirror(Vr *vr, int width, int height);
