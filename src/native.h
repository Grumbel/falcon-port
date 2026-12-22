/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "panorama.h"
#include "scene.h"
#include "vga.h"

typedef struct {
    int x, y, width, height; // GL viewport, origin at the bottom left
} NativeArea;

/* Requires a current OpenGL 3.3 core context. */
bool native_init(void);
void native_quit(void);
/* Uploads the visible page. The return value is the scene shown on it,
   or null if the page has no 3D graphics from the last few frames. */
const Scene *native_update(const Vga *vga, const SceneCapture *capture);
/* Scene at the resolution of the area, seen from the guest's camera. */
void native_scene(const Scene *scene, NativeArea area);
/* World in any direction. The column-major matrix takes the guest's
   camera space (X right, Y down, Z forward) to clip space with W along
   the line of sight. Uses the current GL viewport. */
void native_panorama(const Panorama *panorama, const float clip_from_camera[16]);
/* The guest's own projection of a view over the whole VGA page. */
void native_camera(const SceneView *view, float out[16]);
/* VGA pixels. Leaves out the ones replaced by the scene, if given. */
void native_overlay(const Scene *scene, NativeArea area);

/* Column-major 4x4 matrices */
void matrix_multiply(const float a[16], const float b[16], float out[16]);
/* Turns camera space, positive degrees to the right and up. */
void matrix_look(float yaw, float pitch, float out[16]);
