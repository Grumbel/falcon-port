/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <unicorn/unicorn.h>

typedef struct {
    float x, y, z;
} ScenePoint;

/* The viewport and projection of a run of commands. Screen units are
   VGA pixels, camera space has X right, Y down and Z forward. */
typedef struct {
    int left, top, right, bottom; // Inclusive
    float cx, cy, focal;
} SceneView;

enum { SCENE_HORIZON, SCENE_POLYGON, SCENE_LINE };

typedef struct {
    uint8_t kind, view, color;
    uint8_t coverage; // Set pixels in the 8x8 fill mask, 64 when solid
    bool cull;
    uint16_t first, count;
} SceneCommand;

typedef struct {
    ScenePoint down; // Unit vector in camera space
    uint8_t sky, ground;
    bool haze;
} SceneHorizon;

enum { SCENE_POINTS = 32768, SCENE_COMMANDS = 8192, SCENE_VIEWS = 16, SCENE_HISTORY = 4 };

/* Commands are in the painter's order of the guest. */
typedef struct {
    uint8_t id; // Matches the VGA pixel tags. Zero is unused.
    unsigned point_count, command_count, view_count;
    SceneView views[SCENE_VIEWS];
    SceneHorizon horizon[SCENE_VIEWS]; // Indexed by view
    SceneCommand commands[SCENE_COMMANDS];
    ScenePoint points[SCENE_POINTS];
} Scene;

/* Read-only observer of the 3D code in FALCONCD.EXE. While the guest
   draws something captured here, tag holds the id of the scene.
   Otherwise it is zero. */
typedef struct {
    Scene history[SCENE_HISTORY];
    unsigned current;
    uint8_t tag, *vga_tag;
    bool checked, supported, flipped, captured;
    uint32_t end; // Block that ends the current draw
} SceneCapture;

void scene_init(SceneCapture *s, uint8_t *vga_tag);
void scene_block(SceneCapture *s, uc_engine *cpu, const uint8_t *mem, uint32_t pc);
/* The guest selected another display page. */
void scene_flip(SceneCapture *s);
const Scene *scene_find(const SceneCapture *s, uint8_t id);
