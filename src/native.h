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
/* Marks on the ground near the viewer, on by default */
void native_speckle(bool on);
/* Uploads a page for the functions below. */
void native_upload(const VgaPage *page);
/* The mark of the 3D scene on a page, or zero. */
uint8_t native_scene_id(const VgaPage *page);
/* Scene at the resolution of the area, seen from the guest's camera. */
void native_scene(const Scene *scene, NativeArea area);
/* World in any direction. The column-major matrix takes the guest's
   camera space (X right, Y down, Z forward) to clip space with W along
   the line of sight. Uses the current GL viewport. */
void native_panorama(const Panorama *panorama, const float clip_from_camera[16]);
/* The guest's own projection of a view over the whole VGA page. */
void native_camera(const SceneView *view, float out[16]);
/* VGA pixels. Leaves out the ones with the mark of the scene, unless zero. */
void native_overlay(uint8_t scene, NativeArea area);
/* Parts of the page in space, along the rays of the guest's camera at the
   given distance ahead. The HUD consists of the symbols over the world.
   The frame is the rest without the world. */
typedef enum { NATIVE_ALL, NATIVE_HUD, NATIVE_FRAME } NativeLayer; // See native_symbols.
void native_layer(NativeLayer layer, uint8_t scene, const SceneView *view, float distance,
                  const float clip_from_camera[16]);
/* The HUD, seen through the opening of a frame at another distance */
void native_symbols(uint8_t scene, const SceneView *view, float distance, float frame,
                    const float clip_from_camera[16]);

/* Column-major 4x4 matrices */
void matrix_multiply(const float a[16], const float b[16], float out[16]);
/* Turns camera space, positive degrees to the right and up. */
void matrix_look(float yaw, float pitch, float out[16]);
