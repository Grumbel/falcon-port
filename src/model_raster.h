/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "model_view.h"

enum { MODEL_ROWS = 200 };

typedef struct {
    unsigned subdivision;
    uint8_t pattern[8];
    uint8_t map[256], palette[768];
} ModelPaint;

typedef struct {
    int top, bottom;         // Inclusive
    int edge[MODEL_ROWS][2]; // Retain the guest's two edge directions.
} ModelSpans;

bool model_raster(const ModelPacket *packet, unsigned subdivision, ModelSpans *spans);
