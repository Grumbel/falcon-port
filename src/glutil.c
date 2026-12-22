/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "glutil.h"

#include <stdio.h>

static GLuint shader(GLenum stage, bool es, const char *body)
{
    const char *src[] = {es ? "#version 100\n" : "#version 330 core\n",
                         es && stage == GL_FRAGMENT_SHADER ? "precision mediump float;\n" : "",
                         es ? "#define INPUT attribute\n#define OUTPUT varying mediump\n"
                            : "#define INPUT in\n#define OUTPUT out\n",
                         body};
    GLuint id = glCreateShader(stage);
    glShaderSource(id, sizeof src / sizeof *src, src, NULL);
    glCompileShader(id);
    GLint ok;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(id, sizeof(log), NULL, log);
        fprintf(stderr, "Shader error: %s\n", log);
        glDeleteShader(id);
        return 0;
    }
    return id;
}

GLuint gl_program(bool es, const char *vertex, const char *fragment, const char *const *attributes)
{
    GLuint vs = shader(GL_VERTEX_SHADER, es, vertex);
    GLuint fs = shader(GL_FRAGMENT_SHADER, es, fragment);
    if (!vs || !fs)
        return 0;
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    for (GLuint i = 0; attributes[i]; ++i)
        glBindAttribLocation(program, i, attributes[i]);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "Link error: %s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static void cross(const float *o, const float *a, const float *b, float out[3])
{
    for (int i = 0; i < 3; ++i) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        out[i] = (a[j] - o[j]) * (b[k] - o[k]) - (a[k] - o[k]) * (b[j] - o[j]);
    }
}

static float side(const float *normal, const float *a, const float *b, const float *c)
{
    float u[3];
    cross(a, b, c, u);
    return normal[0] * u[0] + normal[1] * u[1] + normal[2] * u[2];
}

unsigned triangulate(const float (*p)[3], unsigned n, uint8_t *out)
{
    uint8_t left[64];
    if (n < 3 || n > sizeof left)
        return 0;
    float normal[3] = {0};
    for (unsigned i = 0; i < n; ++i)
        left[i] = i;
    for (unsigned i = 1; i + 1 < n; ++i) {
        float u[3];
        cross(p[0], p[i], p[i + 1], u);
        for (int j = 0; j < 3; ++j)
            normal[j] += u[j];
    }
    unsigned count = 0;
    for (; n >= 3; --n) {
        unsigned ear = 1;
        for (unsigned i = 0; i < n && n > 3; ++i) {
            const float *a = p[left[(i + n - 1) % n]], *b = p[left[i]], *c = p[left[(i + 1) % n]];
            if (side(normal, a, b, c) <= 0)
                continue;
            bool inside = false;
            for (unsigned j = 0; j < n && !inside; ++j) {
                if (j == i || j == (i + 1) % n || j == (i + n - 1) % n)
                    continue;
                const float *q = p[left[j]];
                inside = side(normal, a, b, q) >= 0 && side(normal, b, c, q) >= 0 &&
                         side(normal, c, a, q) >= 0;
            }
            if (!inside) {
                ear = i;
                break;
            }
        }
        out[count++] = left[(ear + n - 1) % n];
        out[count++] = left[ear];
        out[count++] = left[(ear + 1) % n];
        for (unsigned j = ear; j + 1 < n; ++j)
            left[j] = left[j + 1];
    }
    return count;
}
