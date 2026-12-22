/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "model.h"

typedef struct {
    int16_t basis[3][3], translation[3];
    int focal, cx, cy, top, bottom;
} ModelCamera;

typedef struct {
    int16_t xyz[3];
    uint16_t clip;
    int16_t x, y;
} ModelProjection;

// Returns model->count when the selected range has no mesh.
unsigned model_level(const Model *model, unsigned range, int detail);
unsigned model_octant(const ModelCamera *camera, const ModelPoint helpers[4]);
ModelProjection model_project(const ModelCamera *camera, ModelPoint point, bool helper);

// Clipped edges and faces in display-list order. Points are borrowed
// for the duration of the callback. A null color map selects identity.
enum { MODEL_CLIP_LIMIT = 50 };
typedef struct {
    unsigned primitive, source, color, count;
    const ModelProjection *points;
    unsigned flags;
    bool clipped;
} ModelPacket;

typedef bool (*ModelEmit)(void *user, const ModelPacket *packet);
bool model_submit(const ModelMesh *mesh, const ModelCamera *camera, const ModelProjection *points,
                  const uint8_t *map, ModelEmit emit, void *user);
