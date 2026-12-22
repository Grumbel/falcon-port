/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "ems.h"
#include "scene.h"

enum { PANORAMA_FACES = 4 };

/* The world in all directions from the guest's camera. Each face covers
   90 degrees of heading. */
typedef struct {
    uint8_t id;         // Of the regular scene from the same guest frame
    float camera[3][3]; // World axis to camera axis
    const Scene *scene[PANORAMA_FACES];
} Panorama;

typedef struct PanoramaCapture PanoramaCapture;

/* Runs the guest's world drawing code on copies of the machine with the
   camera turned. The original machine is only read. */
PanoramaCapture *panorama_create(void);
void panorama_destroy(PanoramaCapture *p);
/* Call for every executed block. next_id is the upcoming scene. */
void panorama_block(PanoramaCapture *p, uc_engine *cpu, const uint8_t *mem, const Ems *ems,
                    uint32_t pc, uint8_t next_id);
/* Waits for the faces of a completed guest frame and makes them current. */
void panorama_show(PanoramaCapture *p, uint8_t id);
/* The faces that belong to a scene, or null. A result stays valid until
   another scene is found. Any one thread. */
const Panorama *panorama_acquire(PanoramaCapture *p, uint8_t id);
