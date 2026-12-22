/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "../model_raster.h"

typedef struct {
    ModelCamera camera;
    unsigned range, level, pose, octant;
    bool packets;
    ModelPaint paint;
} PlayerDraw;

bool trace_load(const char *path, const Model *model, PlayerDraw **draws, unsigned *count,
                bool list);
