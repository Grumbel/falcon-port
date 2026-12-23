/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <unicorn/unicorn.h>

typedef struct {
    float x, y, z;
} ScenePoint;

/* World axes point east, down and north, in half feet. Points are
   relative to the camera, so they are exact near the viewer. */
#define SCENE_METERS 0.1524f

/* The viewport and projection of a run of commands. Screen units are
   VGA pixels, camera space has X right, Y down and Z forward. */
typedef struct {
    int left, top, right, bottom; // Inclusive
    float cx, cy, focal;
    float camera[3][3];      // World axis to camera axis
    int32_t north, east, up; // Position of the camera in the world
} SceneView;

/* Pixel mark for the head-up display, and the number of driver routines
   that draw it */
enum { SCENE_HUD = 255, SCENE_SYMBOLS = 7 };

/* Colors of flat ground in every theater */
enum { SCENE_WATER = 199, SCENE_LAND = 204 };

enum { SCENE_HORIZON, SCENE_POLYGON, SCENE_LINE, SCENE_SPRITE };

typedef struct {
    uint8_t kind, view, color;
    uint8_t coverage; // Set pixels in the 8x8 fill mask, 64 when solid
    bool cull;
    bool ground;           // Water, open land or part of the height field
    bool distant;          // Hills that the guest leaves out or draws coarsely
    uint16_t first, count; // Points, or the index of a sprite
    bool shaded;           // Between the colors of up to four corners
    uint8_t shades[4];
} SceneCommand;

/* A bitmap that faces the viewer, such as the sun or smoke */
typedef struct {
    ScenePoint center;
    float size[2];  // World units, or infinite to always use the limit
    float limit[2]; // Largest size in VGA pixels
    uint16_t width, height;
    uint32_t source, texels; // Guest address, start in the scene's texels
    uint8_t key;             // Transparent color
} SceneSprite;

typedef struct {
    uint8_t sky, ground;
    bool haze;
} SceneHorizon;

enum { SCENE_POINTS = 32768, SCENE_COMMANDS = 8192, SCENE_VIEWS = 16, SCENE_HISTORY = 4 };
enum { SCENE_SPRITES = 256, SCENE_TEXELS = 65536 };

/* Commands are in the painter's order of the guest. */
typedef struct {
    uint8_t id; // Matches the VGA pixel marks. Neither zero nor SCENE_HUD.
    unsigned point_count, command_count, view_count, sprite_count, texel_count;
    SceneView views[SCENE_VIEWS];
    SceneHorizon horizon[SCENE_VIEWS]; // Indexed by view
    SceneCommand commands[SCENE_COMMANDS];
    ScenePoint points[SCENE_POINTS];
    SceneSprite sprites[SCENE_SPRITES];
    uint8_t texels[SCENE_TEXELS];
} Scene;

/* Where the guest placed the mesh it is about to draw. */
typedef struct {
    bool valid, terrain;
    unsigned segment, address; // Of the instance
    float offset[3];           // World units
} SceneObject;

/* Read-only observer of the 3D code in FALCONCD.EXE. While the guest
   draws something captured here, tag holds the id of the scene. It holds
   SCENE_HUD for other lines, text and masks. The VGA ignores it where
   the page doesn't show the world, such as on the instruments.
   Otherwise it is zero. */
typedef struct {
    Scene history[SCENE_HISTORY];
    unsigned current;
    uint8_t tag, *vga_tag;
    bool checked, supported, flipped, captured;
    bool hills; // The scene has the distant hills.
    SceneObject object;
    uint32_t driver, hud[SCENE_SYMBOLS]; // VGA driver and its entries for symbols
    uint32_t symbols;                    // Block that ends the current one
    float widen_x, widen_y;              // Undo a squeezed camera matrix, normally 1
    uint32_t end;                        // Block that ends the current draw
} SceneCapture;

void scene_init(SceneCapture *s, uint8_t *vga_tag);
void scene_block(SceneCapture *s, uc_engine *cpu, const uint8_t *mem, uint32_t pc);
/* The guest selected another display page. */
void scene_flip(SceneCapture *s);
/* The scene to which the next command will go. */
uint8_t scene_next(const SceneCapture *s);
const Scene *scene_find(const SceneCapture *s, uint8_t id);
