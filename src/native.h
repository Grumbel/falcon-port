/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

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
/* VGA pixels. Leaves out the ones replaced by the scene, if given. */
void native_overlay(const Scene *scene, NativeArea area);
