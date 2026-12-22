/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    size_t size;
    unsigned count;
    bool bundle;
} ModelArchive;

typedef struct {
    unsigned distance, type, offset, poses, row, mode;
} ModelLevel;

/* Borrows the archive bytes. Offsets are relative to data, including for
   bundled aircraft whose different headers share the same vertex arrays. */
typedef struct {
    const uint8_t *data;
    size_t size;
    char name[9];
    unsigned count;
    ModelLevel levels[16];
} Model;

typedef struct {
    float x, y, z;
} ModelPoint;

typedef struct {
    uint16_t flags, color, offset;
    unsigned cursor; // Offset of the count word within the payload.
    unsigned count;
    uint16_t indices[16];
} ModelPrimitive;

typedef struct {
    unsigned point_count, primitive_count;
    unsigned descriptor, group_count;
    bool directional; // First part starts with four view helpers.
    uint16_t groups[512];
    ModelPoint points[512];
    ModelPrimitive primitives[512];
} ModelMesh;

bool model_archive(ModelArchive *archive, const uint8_t *data, size_t size, bool bundle);
bool model_open(Model *model, const ModelArchive *archive, unsigned index);
/* A valid header may have zero mesh levels (e.g. strobe effects). */
bool model_decode(ModelMesh *mesh, const Model *model, unsigned level, unsigned pose,
                  unsigned octant);
