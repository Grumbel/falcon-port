/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include "../model_raster.h"

enum { SIDEBAR = 202, TOP = 76, FOOT = 56, ROW = 26 };
enum Style { LIT, PALETTE, EDGES, WIRE, STYLE_COUNT };

typedef struct {
    int width, height;
    float yaw, pitch, zoom, pan_x, pan_y;
    enum Style style;
    bool hide_ui;
    unsigned highlight; // one-based draw index, zero disables
    const ModelCamera *camera;
    ModelPoint center;
    float span;
} View;

bool render_init(bool es);
void render_quit(void);
unsigned view_octant(const View *view);
void view_fit(View *v, const Model *m, unsigned level);
void render_begin(const View *view);
void render_mesh(const View *view, const ModelMesh *mesh, const uint8_t palette[768]);
bool render_packets(const View *view, const ModelMesh *mesh, const ModelProjection *points,
                    const ModelPaint *paint, bool *highlight_visible);
void rect(int x, int y, int w, int h, unsigned rgb);
void label(int x, int y, unsigned rgb, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
bool render_end(const View *view, const char *snapshot);
