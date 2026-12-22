/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "native.h"
#include "glutil.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    ScenePoint a, b;    // b is the far end of a line
    float side, extent; // Corner of a line in half widths, zero for polygons
    float color, alpha;
} Vertex;

enum { VERTICES = 65536, ROWS = 1024 };

static GLuint flat_program, horizon_program, overlay_program;
static GLuint vao, empty_vao, buffer, pixel_texture, mark_texture, palette_texture;
static Vertex vertices[VERTICES];
static unsigned vertex_count;
static int page_height;

/* Camera space to clip space, the same linear map the guest applies
   before dividing by Z. No depth buffer: the guest sorts its objects. */
static const char flat_vertex[] =
    "INPUT vec3 a; INPUT vec3 b; INPUT vec2 corner; INPUT vec2 paint;\n"
    "uniform mat4 projection; uniform vec2 pixel;\n"
    "flat OUTPUT int color; flat OUTPUT float alpha;\n"
    "void main(){\n"
    " vec4 p=projection*vec4(a,1.0);\n"
    " if(corner.x!=0.0){\n"
    "  vec4 q=projection*vec4(b,1.0);\n"
    "  if(p.w<1.0&&q.w>1.0) p=mix(p,q,(1.0-p.w)/(q.w-p.w));\n"
    "  else if(q.w<1.0&&p.w>1.0) q=mix(q,p,(1.0-q.w)/(p.w-q.w));\n"
    "  if(p.w>=1.0&&q.w>=1.0){\n"
    "   vec2 d=(q.xy/q.w-p.xy/p.w)/pixel;\n"
    "   d=dot(d,d)<1e-6?vec2(1,0):normalize(d);\n"
    "   p.xy+=(corner.x*vec2(-d.y,d.x)-corner.y*d)*pixel*p.w;\n"
    "  }\n"
    " }\n"
    " gl_Position=p; color=int(paint.x+0.5); alpha=paint.y;\n"
    "}\n";
static const char flat_fragment[] =
    "flat in int color; flat in float alpha; out vec4 result; uniform sampler2D palette;\n"
    "void main(){ result=vec4(texelFetch(palette,ivec2(color,0),0).rgb,alpha); }\n";

static const char quad_vertex[] = "OUTPUT vec2 pos;\n"
                                  "void main(){ pos=vec2(gl_VertexID&1,gl_VertexID>>1);\n"
                                  " gl_Position=vec4(pos*2.0-1.0,0.0,1.0); }\n";
/* The guest shades from 194 at the horizon to 186 over 1085/64 pixels
   above it, and from four below the ground color over half as many
   pixels below. Both are at a focal length of 318. */
static const char horizon_fragment[] =
    "in vec2 pos; out vec4 result; uniform sampler2D palette;\n"
    "uniform mat4 unproject; uniform vec3 down; uniform vec2 colors; uniform bool haze;\n"
    "vec3 ramp(float c){ return mix(texelFetch(palette,ivec2(int(c),0),0),\n"
    "  texelFetch(palette,ivec2(min(int(c)+1,255),0),0),fract(c)).rgb; }\n"
    "void main(){\n"
    " vec3 dir=(unproject*vec4(pos*2.0-1.0,0.0,1.0)).xyz;\n"
    " float up=-dot(normalize(dir),down);\n"
    " up/=sqrt(max(1.0-up*up,1e-6));\n"
    " float above=up/0.0533, below=-up/0.0267, c=up>0.0?colors.x:colors.y;\n"
    " if(haze&&up>=0.0&&above<1.0) c=mix(194.0,186.0,above);\n"
    " if(haze&&up<0.0&&below<1.0) c=mix(colors.y-4.0,colors.y,below);\n"
    " result=vec4(ramp(c),1.0);\n"
    "}\n";

static const char overlay_fragment[] =
    "in vec2 pos; out vec4 result; uniform sampler2D palette;\n"
    "uniform usampler2D pixels, marks; uniform vec2 size; uniform uint scene;\n"
    "void main(){\n"
    " ivec2 p=ivec2(min(vec2(pos.x,1.0-pos.y)*size,size-1.0));\n"
    // The guest leaves the first column black.
    " ivec2 q=ivec2(max(p.x,1),p.y);\n"
    " if(scene!=0u&&texelFetch(marks,q,0).r==scene) discard;\n"
    " result=vec4(texelFetch(palette,ivec2(texelFetch(pixels,p,0).r,0),0).rgb,1.0);\n"
    "}\n";

static GLuint texture(GLenum format, int width, int height)
{
    GLuint id;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    if (format == GL_R8UI)
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE,
                     NULL);
    else
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    return id;
}

static void samplers(GLuint program)
{
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "palette"), 0);
    glUniform1i(glGetUniformLocation(program, "pixels"), 1);
    glUniform1i(glGetUniformLocation(program, "marks"), 2);
}

bool native_init(void)
{
    static const char *const attributes[] = {"a", "b", "corner", "paint", NULL};
    flat_program = gl_program(false, flat_vertex, flat_fragment, attributes);
    horizon_program = gl_program(false, quad_vertex, horizon_fragment, attributes + 4);
    overlay_program = gl_program(false, quad_vertex, overlay_fragment, attributes + 4);
    if (!flat_program || !horizon_program || !overlay_program)
        return false;
    samplers(flat_program);
    samplers(horizon_program);
    samplers(overlay_program);
    palette_texture = texture(GL_RGB8, 256, 1);
    pixel_texture = texture(GL_R8UI, VGA_WIDTH, ROWS);
    mark_texture = texture(GL_R8UI, VGA_WIDTH, ROWS);
    glGenVertexArrays(1, &empty_vao);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    const struct {
        int size;
        size_t offset;
    } layout[] = {{3, offsetof(Vertex, a)},
                  {3, offsetof(Vertex, b)},
                  {2, offsetof(Vertex, side)},
                  {2, offsetof(Vertex, color)}};
    for (int i = 0; i < 4; ++i) {
        glVertexAttribPointer(i, layout[i].size, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                              (void *)layout[i].offset);
        glEnableVertexAttribArray(i);
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    return glGetError() == GL_NO_ERROR;
}

void native_quit(void)
{
    GLuint textures[] = {pixel_texture, mark_texture, palette_texture}, arrays[] = {vao, empty_vao};
    glDeleteTextures(3, textures);
    glDeleteVertexArrays(2, arrays);
    glDeleteBuffers(1, &buffer);
    glDeleteProgram(flat_program);
    glDeleteProgram(horizon_program);
    glDeleteProgram(overlay_program);
}

const Scene *native_update(const Vga *vga, const SceneCapture *capture)
{
    static uint8_t pixels[ROWS * VGA_WIDTH], marks[ROWS * VGA_WIDTH];
    uint8_t palette[768];
    for (int i = 0; i < 768; ++i)
        palette[i] = vga->dac[i] * 255u / 63;
    page_height = vga_height(vga);
    vga_read(vga, pixels, marks);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, pixel_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VGA_WIDTH, page_height, GL_RED_INTEGER,
                    GL_UNSIGNED_BYTE, pixels);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, mark_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VGA_WIDTH, page_height, GL_RED_INTEGER,
                    GL_UNSIGNED_BYTE, marks);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, palette_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGB, GL_UNSIGNED_BYTE, palette);

    unsigned count[256] = {0}, best = 0;
    for (int i = 0; i < page_height * VGA_WIDTH; ++i)
        ++count[marks[i]];
    count[0] = 0;
    for (unsigned i = 1; i < 256; ++i)
        if (count[i] > count[best])
            best = i;
    return scene_find(capture, best);
}

static Vertex *append(unsigned count)
{
    if (vertex_count + count > VERTICES)
        return NULL;
    vertex_count += count;
    return &vertices[vertex_count - count];
}

/* The guest's test on the first three corners. */
static bool backface(const ScenePoint *p)
{
    float u[3] = {p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z};
    float v[3] = {p[2].x - p[1].x, p[2].y - p[1].y, p[2].z - p[1].z};
    return (u[1] * v[2] - u[2] * v[1]) * p[1].x + (u[2] * v[0] - u[0] * v[2]) * p[1].y +
               (u[0] * v[1] - u[1] * v[0]) * p[1].z <
           0;
}

static void line(const ScenePoint *p, unsigned count, const SceneCommand *c)
{
    static const int8_t corners[6][2] = {{0, -1}, {0, 1}, {1, -1}, {1, -1}, {0, 1}, {1, 1}};
    for (unsigned i = 0; i + 1 < count; ++i) {
        Vertex *v = append(6);
        for (unsigned j = 0; v && j < 6; ++j) {
            int end = corners[j][0], side = corners[j][1];
            // Seen from the far end the sides swap.
            v[j] = (Vertex){p[i + end], p[i + 1 - end], end ? -side : side,
                            1,          c->color,       c->coverage / 64.f};
        }
    }
}

/* The guest fills at least one pixel per row, which keeps edge-on wings
   and distant aircraft visible. */
static bool thin(const ScenePoint *p, unsigned n, float focal)
{
    float area = 0, longest = 0;
    for (unsigned i = 0; i < n; ++i) {
        const ScenePoint *a = &p[i], *b = &p[(i + 1) % n];
        if (a->z < 1 || b->z < 1)
            return false;
        float ax = a->x / a->z, ay = a->y / a->z, bx = b->x / b->z, by = b->y / b->z;
        area += ax * by - bx * ay;
        longest = fmaxf(longest, hypotf(bx - ax, by - ay));
    }
    return fabsf(area) * focal < longest;
}

static void polygon(const ScenePoint *p, const SceneCommand *c, float focal)
{
    uint8_t order[192];
    if (c->count < 3 || (c->cull && backface(p)))
        return;
    unsigned count = triangulate((const float (*)[3])p, c->count, order);
    Vertex *v = append(count);
    for (unsigned i = 0; v && i < count; ++i)
        v[i] = (Vertex){.a = p[order[i]], .color = c->color, .alpha = c->coverage / 64.f};
    if (thin(p, c->count, focal)) {
        ScenePoint ends[2] = {p[c->count - 1], p[0]};
        line(p, c->count, c);
        line(ends, 2, c);
    }
}

static void flush(void)
{
    if (!vertex_count)
        return;
    glUseProgram(flat_program);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, vertex_count * sizeof(Vertex), vertices, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, vertex_count);
    vertex_count = 0;
}

static void set_view(const SceneView *view, NativeArea area)
{
    /* VGA pixel edges to the area. Pixel centers are at +0.5. */
    float sx = 2.f / VGA_WIDTH, sy = 2.f / page_height, near = 1;
    float x = (view->cx + .5f) * sx - 1, y = 1 - (view->cy + .5f) * sy;
    const float projection[] = {
        view->focal * sx, 0, 0, 0, 0, -view->focal * sy, 0, 0, x, y, 1, 1, 0, 0, -2 * near, 0};
    const float unproject[] = {1 / (view->focal * sx),
                               0,
                               0,
                               0,
                               0,
                               -1 / (view->focal * sy),
                               0,
                               0,
                               0,
                               0,
                               0,
                               0,
                               -x / (view->focal * sx),
                               y / (view->focal * sy),
                               1,
                               1};
    glUseProgram(horizon_program);
    glUniformMatrix4fv(glGetUniformLocation(horizon_program, "unproject"), 1, GL_FALSE, unproject);
    glUseProgram(flat_program);
    glUniformMatrix4fv(glGetUniformLocation(flat_program, "projection"), 1, GL_FALSE, projection);
    // Half the width of a VGA pixel in clip space, a little less for crisper lines
    glUniform2f(glGetUniformLocation(flat_program, "pixel"), .4f * sx, .4f * sy);
    int left = area.width * view->left / VGA_WIDTH;
    int right = area.width * (view->right + 1) / VGA_WIDTH;
    int top = area.height * view->top / page_height;
    int bottom = area.height * (view->bottom + 1) / page_height;
    glScissor(area.x + left, area.y + area.height - bottom, right > left ? right - left : 0,
              bottom > top ? bottom - top : 0);
}

void native_scene(const Scene *scene, NativeArea area)
{
    glViewport(area.x, area.y, area.width, area.height);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    int view = -1;
    for (unsigned i = 0; i < scene->command_count; ++i) {
        const SceneCommand *c = &scene->commands[i];
        if (c->view != view || vertex_count > VERTICES - 1024) {
            flush();
            view = c->view;
            set_view(&scene->views[view], area);
        }
        if (c->kind == SCENE_POLYGON)
            polygon(scene->points + c->first, c, scene->views[view].focal);
        else if (c->kind == SCENE_LINE)
            line(scene->points + c->first, c->count, c);
        else {
            flush();
            const SceneHorizon *h = &scene->horizon[view];
            glUseProgram(horizon_program);
            glUniform3f(glGetUniformLocation(horizon_program, "down"), h->down.x, h->down.y,
                        h->down.z);
            glUniform2f(glGetUniformLocation(horizon_program, "colors"), h->sky, h->ground);
            glUniform1i(glGetUniformLocation(horizon_program, "haze"), h->haze);
            glBindVertexArray(empty_vao);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
    }
    flush();
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
}

void native_overlay(const Scene *scene, NativeArea area)
{
    glViewport(area.x, area.y, area.width, area.height);
    glUseProgram(overlay_program);
    glUniform2f(glGetUniformLocation(overlay_program, "size"), VGA_WIDTH, page_height);
    glUniform1ui(glGetUniformLocation(overlay_program, "scene"), scene ? scene->id : 0);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
