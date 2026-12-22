/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "render.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <math.h>
#include <stdarg.h>
#include <stdio.h>

typedef struct {
    ModelPoint pos;
    uint8_t rgba[4];
    float u, v;
} Vertex;

static GLuint program, buffer, vao, atlas;
static GLint transform;
static Vertex batch[4096];
static unsigned used;
static GLenum mode;

static GLuint shader(GLenum stage, bool es, const char *body)
{
    const char *src[] = {es ? "#version 100\n" : "#version 330 core\n",
                         es && stage == GL_FRAGMENT_SHADER ? "precision mediump float;\n" : "",
                         es ? "#define INPUT attribute\n#define OUTPUT varying mediump\n"
                            : "#define INPUT in\n#define OUTPUT out\n",
                         body};
    GLuint id = glCreateShader(stage);
    glShaderSource(id, SDL_arraysize(src), src, NULL);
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

// ASCII glyphs in 12 x 20 cells. Cell zero supplies opaque white for geometry.
static bool font_init(void)
{
    static uint8_t pixels[160][192][4];
    FT_Library library;
    FT_Face face;
    if (FT_Init_FreeType(&library))
        return false;
    if (FT_New_Face(library, VIEWER_FONT, 0, &face)) {
        FT_Done_FreeType(library);
        return false;
    }
    bool ok = !FT_Set_Pixel_Sizes(face, 0, 15);
    for (int c = 32; ok && c < 127; ++c) {
        if (FT_Load_Char(face, c, FT_LOAD_RENDER)) {
            ok = false;
            break;
        }
        FT_GlyphSlot g = face->glyph;
        for (unsigned j = 0; j < g->bitmap.rows; ++j) {
            for (unsigned i = 0; i < g->bitmap.width; ++i) {
                int x = (int)i + 1 + g->bitmap_left, y = (int)j + 15 - g->bitmap_top;
                if (x >= 0 && x < 12 && y >= 0 && y < 20)
                    pixels[c / 16 * 20 + y][c % 16 * 12 + x][3] =
                        g->bitmap.buffer[j * g->bitmap.pitch + i];
            }
        }
    }
    FT_Done_Face(face);
    FT_Done_FreeType(library);
    pixels[0][0][3] = 255;
    glGenTextures(1, &atlas);
    glBindTexture(GL_TEXTURE_2D, atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 192, 160, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return ok;
}

bool render_init(bool es)
{
    GLuint vs = shader(
        GL_VERTEX_SHADER, es,
        "INPUT vec3 pos; INPUT vec4 tint; INPUT vec2 uv; uniform mat4 mvp;\n"
        "OUTPUT vec4 color; OUTPUT vec2 tex;\n"
        "void main(){ gl_Position=mvp*vec4(pos,1.0); gl_PointSize=3.0; color=tint; tex=uv; }");
    GLuint fs = shader(
        GL_FRAGMENT_SHADER, es,
        "#ifdef GL_ES\nvarying vec4 color; varying vec2 tex;\n"
        "#define result gl_FragColor\n#define sampleTex texture2D\n"
        "#else\nin vec4 color; in vec2 tex; out vec4 result;\n#define sampleTex texture\n#endif\n"
        "uniform sampler2D atlas;\n"
        "void main(){ result=vec4(color.rgb,color.a*sampleTex(atlas,tex).a); }");
    if (!vs || !fs)
        return false;
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "pos");
    glBindAttribLocation(program, 1, "tint");
    glBindAttribLocation(program, 2, "uv");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "Link error: %s\n", log);
        return false;
    }
    glUseProgram(program);
    transform = glGetUniformLocation(program, "mvp");
    if (!es) {
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glEnable(GL_PROGRAM_POINT_SIZE);
    }
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), NULL);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex),
                          (void *)offsetof(Vertex, rgba));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, u));
    for (int i = 0; i < 3; ++i)
        glEnableVertexAttribArray(i);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthFunc(GL_LEQUAL);
    return font_init() && glGetError() == GL_NO_ERROR;
}

void render_quit(void)
{
    glDeleteTextures(1, &atlas);
    glDeleteBuffers(1, &buffer);
    if (vao)
        glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
}

static void flush(void)
{
    if (used) {
        glBufferData(GL_ARRAY_BUFFER, used * sizeof(Vertex), batch, GL_STREAM_DRAW);
        glDrawArrays(mode, 0, used);
        used = 0;
    }
}

static void reserve(GLenum kind, unsigned count)
{
    if (mode != kind || used + count > SDL_arraysize(batch))
        flush();
    mode = kind;
}

static Vertex vertex(ModelPoint p, unsigned rgb)
{
    return (Vertex){p, {rgb >> 16, rgb >> 8, rgb, 255}, 0.5f / 192, 0.5f / 160};
}

static void quad(int x, int y, int w, int h, unsigned rgb, unsigned glyph)
{
    reserve(GL_TRIANGLES, 6);
    const int corners[] = {0, 1, 2, 2, 1, 3};
    for (unsigned i = 0; i < 6; ++i) {
        int a = corners[i] & 1, b = corners[i] >> 1;
        Vertex v = vertex((ModelPoint){x + w * a, y + h * b, 0}, rgb);
        if (glyph) {
            v.u = (glyph % 16 + a) / 16.f;
            v.v = (glyph / 16 + b) / 8.f;
        }
        batch[used++] = v;
    }
}

void rect(int x, int y, int w, int h, unsigned rgb)
{
    quad(x, y, w, h, rgb, 0);
}

void label(int x, int y, unsigned rgb, const char *fmt, ...)
{
    char text[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    for (const char *p = text; *p; ++p, x += 9)
        quad(x, y, 12, 20, rgb, *p >= 32 && *p <= 126 ? *p : '?');
}

static ModelPoint camera(const View *v)
{
    float c = cosf(v->pitch);
    return (ModelPoint){c * sinf(v->yaw), -sinf(v->pitch), c * cosf(v->yaw)};
}

unsigned view_octant(const View *v)
{
    ModelPoint dir = camera(v);
    return (dir.x < 0) | ((dir.z >= 0) << 1) | ((dir.y > 0) << 2);
}

static void screen(const View *v)
{
    float matrix[] = {2.f / v->width, 0, 0, 0, 0, -2.f / v->height, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    glUniformMatrix4fv(transform, 1, GL_FALSE, matrix);
}

void render_begin(const View *v)
{
    glViewport(0, 0, v->width, v->height);
    glClearColor(.055f, .077f, .105f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    screen(v);
    if (!v->hide_ui) {
        int cx = (v->width + SIDEBAR) / 2, cy = (v->height + TOP - FOOT) / 2;
        for (int i = cx % 48; i < v->width; i += 48)
            rect(i, 0, 1, v->height, i == cx ? 0x233440 : 0x16212b);
        for (int i = cy % 48; i < v->height; i += 48)
            rect(0, i, v->width, 1, i == cy ? 0x233440 : 0x16212b);
    }
}

static ModelPoint sub(ModelPoint a, ModelPoint b)
{
    return (ModelPoint){a.x - b.x, a.y - b.y, a.z - b.z};
}

static float dot(ModelPoint a, ModelPoint b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static ModelPoint cross(ModelPoint a, ModelPoint b)
{
    return (ModelPoint){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

void view_fit(View *v, const Model *m, unsigned level)
{
    // Use a common frame for every pose and view, skipping unused helper
    // points such as the aircraft basis vectors.
    ModelPoint lo = {1e9, 1e9, 1e9}, hi = {-1e9, -1e9, -1e9};
    ModelMesh mesh;
    for (unsigned pose = 0; level < m->count && pose < m->levels[level].poses; ++pose) {
        for (unsigned octant = 0; octant < 8; ++octant) {
            if (!model_decode(&mesh, m, level, pose, octant))
                continue;
            for (unsigned i = 0; i < mesh.primitive_count; ++i) {
                const ModelPrimitive *p = &mesh.primitives[i];
                for (unsigned j = 0; j < p->count; ++j) {
                    ModelPoint q = mesh.points[p->indices[j]];
                    lo = (ModelPoint){fminf(lo.x, q.x), fminf(lo.y, q.y), fminf(lo.z, q.z)};
                    hi = (ModelPoint){fmaxf(hi.x, q.x), fmaxf(hi.y, q.y), fmaxf(hi.z, q.z)};
                }
            }
        }
    }
    v->center = (ModelPoint){(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
    ModelPoint size = sub(hi, lo);
    v->span = fmaxf(1, fmaxf(size.x, fmaxf(size.y, size.z)));
}

static void project(const View *v, int w, int h, bool pixels)
{
    if (v->camera) {
        // The DOS camera looks along +Z, with positive Y down. Fit the
        // original viewport without stretching or rounding to VGA pixels.
        const ModelCamera *c = v->camera;
        float height = c->bottom - c->top + 1;
        float scale = fminf(w / (2.f * c->cx), h / height) * v->zoom;
        float sx = 2 * scale / w, sy = 2 * scale / h;
        if (pixels) {
            float matrix[] = {sx,
                              0,
                              0,
                              0,
                              0,
                              -sy,
                              0,
                              0,
                              0,
                              0,
                              1,
                              0,
                              2 * v->pan_x / w - c->cx * sx,
                              (height / 2 + c->top) * sy - 2 * v->pan_y / h,
                              0,
                              1};
            glUniformMatrix4fv(transform, 1, GL_FALSE, matrix);
            return;
        }
        float near = 2, far = 32768;
        float matrix[] = {c->focal * sx,
                          0,
                          0,
                          0,
                          0,
                          -c->focal * sy,
                          0,
                          0,
                          2 * v->pan_x / w,
                          (height / 2 + c->top - c->cy) * sy - 2 * v->pan_y / h,
                          (far + near) / (far - near),
                          1,
                          0,
                          0,
                          -2 * near * far / (far - near),
                          0};
        glUniformMatrix4fv(transform, 1, GL_FALSE, matrix);
        return;
    }
    ModelPoint center = v->center;
    float span = v->span;
    float scale = .93f * fminf(w, h) * v->zoom / span;
    ModelPoint z = camera(v), x = {-cosf(v->yaw), 0, sinf(v->yaw)}, y = cross(z, x);
    float sx = 2 * scale / w, sy = 2 * scale / h, sz = -1 / span;
    float matrix[] = {x.x * sx,
                      y.x * sy,
                      z.x * sz,
                      0,
                      x.y * sx,
                      y.y * sy,
                      z.y * sz,
                      0,
                      x.z * sx,
                      y.z * sy,
                      z.z * sz,
                      0,
                      v->pan_x * 2 / w - dot(center, x) * sx,
                      -v->pan_y * 2 / h - dot(center, y) * sy,
                      -dot(center, z) * sz,
                      1};
    glUniformMatrix4fv(transform, 1, GL_FALSE, matrix);
}

static unsigned color(const uint8_t *rgb, float gain)
{
    unsigned result = 0;
    for (int i = 0; i < 3; i++)
        result = result * 256 + (unsigned)fminf(255, rgb[i] * 255 / 63 * gain);
    return result;
}

static void line(ModelPoint a, ModelPoint b, unsigned rgb)
{
    bool point = a.x == b.x && a.y == b.y && a.z == b.z;
    reserve(point ? GL_POINTS : GL_LINES, 2);
    batch[used++] = vertex(a, rgb);
    if (!point)
        batch[used++] = vertex(b, rgb);
}

static void polygon(ModelPoint *p, int n, const uint8_t *rgb, bool lit)
{
    ModelPoint normal = {0};
    for (int i = 0; i < n; ++i) {
        ModelPoint u = cross(p[i], p[(i + 1) % n]);
        normal.x += u.x;
        normal.y += u.y;
        normal.z += u.z;
    }
    float light = dot(normal, (ModelPoint){.32f, -.84f, .43f});
    // Lift dark VGA colors for inspection while keeping the brightest
    // channel below saturation. Palette mode uses the original DAC values.
    float luminance = fabsf(light) / sqrtf(fmaxf(1, dot(normal, normal)));
    float peak = SDL_max(rgb[0], SDL_max(rgb[1], rgb[2])) / 63.f;
    float gain = (.68f + .32f * luminance) * 2.f / (1 + peak);
    unsigned tint = color(rgb, lit ? gain : 1);
    // Clip ears in the face plane. Several wing roots are concave.
    reserve(GL_TRIANGLES, 3 * (n - 2));
    while (n >= 3) {
        int ear = 1;
        for (int i = 0; i < n && n > 3; ++i) {
            ModelPoint a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
            if (dot(normal, cross(sub(b, a), sub(c, a))) <= 0)
                continue;
            bool inside = false;
            for (int j = 0; j < n; ++j) {
                if (j == i || j == (i + 1) % n || j == (i + n - 1) % n)
                    continue;
                if (dot(normal, cross(sub(b, a), sub(p[j], a))) >= 0 &&
                    dot(normal, cross(sub(c, b), sub(p[j], b))) >= 0 &&
                    dot(normal, cross(sub(a, c), sub(p[j], c))) >= 0)
                    inside = true;
            }
            if (!inside) {
                ear = i;
                break;
            }
        }
        batch[used++] = vertex(p[(ear + n - 1) % n], tint);
        batch[used++] = vertex(p[ear], tint);
        batch[used++] = vertex(p[(ear + 1) % n], tint);
        for (int j = ear; j + 1 < n; ++j)
            p[j] = p[j + 1];
        --n;
    }
}

static bool begin_mesh(const View *v, const ModelMesh *mesh, bool pixels)
{
    flush();
    int left = v->hide_ui ? 0 : SIDEBAR, bottom = v->hide_ui ? 0 : FOOT;
    int w = v->width - left, h = v->height - bottom - (v->hide_ui ? 0 : TOP);
    if (w <= 0 || h <= 0 || !mesh->primitive_count)
        return false;
    glViewport(left, bottom, w, h);
    project(v, w, h, pixels);
    return true;
}

static void end_mesh(const View *v)
{
    flush();
    glViewport(0, 0, v->width, v->height);
    screen(v);
}

typedef struct {
    const ModelPaint *paint;
    unsigned highlight;
    bool visible;
} PacketStyle;

static bool draw_packet(void *user, const ModelPacket *packet)
{
    PacketStyle *style = user;
    if (style->highlight && packet->primitive + 1 != style->highlight)
        return true;
    style->visible = true;
    if (style->highlight) {
        for (unsigned i = 0; i < packet->count; ++i) {
            const ModelProjection *a = &packet->points[i];
            const ModelProjection *b = &packet->points[(i + 1) % packet->count];
            ModelPoint start = {a->x, a->y, 0};
            line(start, start, 0xffbc59);
            if (packet->count > 2 || !i)
                line(start, (ModelPoint){b->x, b->y, 0}, 0xffbc59);
        }
        return true;
    }
    const ModelPaint *paint = style->paint;
    unsigned tint = color(paint->palette + 3 * (packet->color & 255), 1);
    ModelSpans spans;
    if (!model_raster(packet, paint->subdivision, &spans))
        return false;
    for (int y = spans.top; y <= spans.bottom; ++y) {
        int a = spans.edge[y][0], b = spans.edge[y][1];
        int x = SDL_min(a, b), end = SDL_max(a, b);
        if (packet->count > 2 && (packet->flags & 0x8000)) {
            for (; x <= end; ++x)
                if (paint->pattern[y & 7] & (0x80 >> (x & 7)))
                    rect(x, y, 1, 1, tint);
        } else
            rect(x, y, end - x + 1, 1, tint);
    }
    return true;
}

// Keep DOS painter order, including lines interleaved with faces.
bool render_packets(const View *v, const ModelMesh *mesh, const ModelProjection *points,
                    const ModelPaint *paint, bool *highlight_visible)
{
    *highlight_visible = false;
    if (!begin_mesh(v, mesh, true))
        return true;
    PacketStyle style = {.paint = paint};
    bool ok = model_submit(mesh, v->camera, points, paint->map, draw_packet, &style);
    if (ok && v->highlight) {
        style.highlight = v->highlight;
        style.visible = false;
        ok = model_submit(mesh, v->camera, points, paint->map, draw_packet, &style);
        *highlight_visible = style.visible;
    }
    end_mesh(v);
    return ok;
}

void render_mesh(const View *v, const ModelMesh *mesh, const uint8_t palette[768])
{
    if (!begin_mesh(v, mesh, false))
        return;
    glEnable(GL_DEPTH_TEST);
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 0 && v->style == EDGES) {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1, 1);
        }
        for (unsigned i = 0; i < mesh->primitive_count; ++i) {
            const ModelPrimitive *prim = &mesh->primitives[i];
            bool lines = (prim->flags & 3) == 2;
            const uint8_t *rgb = palette + 3 * (prim->color & 255);
            ModelPoint p[SDL_arraysize(prim->indices)];
            unsigned n = prim->count;
            for (unsigned j = 0; j < n; ++j)
                p[j] = mesh->points[prim->indices[j]];
            if (!pass && !lines && v->style != WIRE)
                polygon(p, n, rgb, v->style != PALETTE);
            if (pass && (lines || v->style == EDGES || v->style == WIRE)) {
                unsigned tint = v->style == WIRE ? 0x91e5f6
                                : lines          ? color(rgb, v->style == PALETTE ? 1 : 2)
                                                 : 0x71b9c9;
                for (unsigned j = 0; j < n - lines; ++j)
                    line(p[j], p[(j + 1) % n], tint);
            }
        }
        flush();
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    glDisable(GL_DEPTH_TEST);
    if (v->highlight && v->highlight <= mesh->primitive_count) {
        const ModelPrimitive *p = &mesh->primitives[v->highlight - 1];
        for (unsigned i = 0; i < p->count; ++i) {
            ModelPoint a = mesh->points[p->indices[i]];
            line(a, a, 0xffbc59);
            if (i + 1 < p->count || (p->flags & 3) != 2)
                line(a, mesh->points[p->indices[(i + 1) % p->count]], 0xffbc59);
        }
    }
    end_mesh(v);
}

bool render_end(const View *v, const char *snapshot)
{
    flush();
    if (snapshot) {
        SDL_Surface *s = SDL_CreateSurface(v->width, v->height, SDL_PIXELFORMAT_RGBA32);
        if (!s)
            return false;
        glReadPixels(0, 0, v->width, v->height, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
        bool ok = SDL_FlipSurface(s, SDL_FLIP_VERTICAL) && SDL_SavePNG(s, snapshot);
        SDL_DestroySurface(s);
        if (!ok)
            return false;
    }
    GLenum e = glGetError();
    return e == GL_NO_ERROR || SDL_SetError("OpenGL error 0x%x", e);
}
