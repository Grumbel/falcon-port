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
