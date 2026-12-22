/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <epoxy/gl.h>
#include <stdbool.h>
#include <stdint.h>

/* Compiles for GLSL 3.30 or GLSL ES 1.00. INPUT and OUTPUT name the
   vertex shader qualifiers. Attributes get consecutive locations, the
   list ends with a null pointer. Returns zero after printing errors. */
GLuint gl_program(bool es, const char *vertex, const char *fragment, const char *const *attributes);

/* Ear clipping for simple polygons in their own plane. Writes 3 * (n - 2)
   indices for up to 64 corners and returns that number. */
unsigned triangulate(const float (*points)[3], unsigned n, uint8_t *out);
