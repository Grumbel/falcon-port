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

enum { VERTICES = 65536, ROWS = VGA_ROWS };

static GLuint flat_program, horizon_program, overlay_program;
static GLuint vao, empty_vao, buffer, pixel_texture, mark_texture, palette_texture;
static Vertex vertices[VERTICES];
static unsigned vertex_count;
static int page_height;
static ScenePoint eye; // World position of the viewer, near the origin

/* World axes to clip space. No depth buffer: the guest sorts its objects. */
static const char flat_vertex[] =
    "INPUT vec3 a; INPUT vec3 b; INPUT vec2 corner; INPUT vec2 paint;\n"
    "uniform mat4 projection; uniform vec2 pixel; uniform vec2 heading; out float "
    "gl_ClipDistance[2];\n"
    "flat OUTPUT int color; flat OUTPUT float alpha;\n"
    "void main(){\n"
    " vec4 p=projection*vec4(a,1.0); vec3 at=a;\n"
    " if(corner.x!=0.0){\n"
    "  vec4 q=projection*vec4(b,1.0);\n"
    "  if(p.w<1.0&&q.w>1.0){ float t=(1.0-p.w)/(q.w-p.w); p=mix(p,q,t); at=mix(a,b,t); }\n"
    "  else if(q.w<1.0&&p.w>1.0) q=mix(q,p,(1.0-q.w)/(p.w-q.w));\n"
    "  if(p.w>=1.0&&q.w>=1.0){\n"
    "   vec2 d=(q.xy/q.w-p.xy/p.w)/pixel;\n"
    "   d=dot(d,d)<1e-6?vec2(1,0):normalize(d);\n"
    "   p.xy+=(corner.x*vec2(-d.y,d.x)-corner.y*d)*pixel*p.w;\n"
    "  }\n"
    " }\n"
    // Limits a panorama face to a quarter turn, with some overlap
    " float ahead=1.002*dot(at.xz,heading), right=dot(at.xz,vec2(heading.y,-heading.x));\n"
    " gl_ClipDistance[0]=ahead-right; gl_ClipDistance[1]=ahead+right;\n"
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
    "uniform mat3 unproject; uniform vec3 down; uniform vec2 colors; uniform bool haze;\n"
    "vec3 ramp(float c){ return mix(texelFetch(palette,ivec2(int(c),0),0),\n"
    "  texelFetch(palette,ivec2(min(int(c)+1,255),0),0),fract(c)).rgb; }\n"
    "void main(){\n"
    " vec3 dir=unproject*vec3(pos*2.0-1.0,1.0);\n"
    " float up=-dot(normalize(dir),down);\n"
    " up/=sqrt(max(1.0-up*up,1e-6));\n"
    " float above=up/0.0533, below=-up/0.0267, c=up>0.0?colors.x:colors.y;\n"
    " if(haze&&up>=0.0&&above<1.0) c=mix(194.0,186.0,above);\n"
    " if(haze&&up<0.0&&below<1.0) c=mix(colors.y-4.0,colors.y,below);\n"
    " result=vec4(ramp(c),1.0);\n"
    "}\n";

static const char overlay_vertex[] = "OUTPUT vec2 pos; uniform mat4 place;\n"
                                     "void main(){ pos=vec2(gl_VertexID&1,1-(gl_VertexID>>1)); "
                                     "gl_Position=place*vec4(pos,0.0,1.0); }\n";
/* Nearest neighbor with antialiased borders. Marks select the layer. */
static const char overlay_fragment[] =
    "in vec2 pos; out vec4 result; uniform sampler2D palette;\n"
    "uniform usampler2D pixels, marks; uniform vec2 size; uniform uint scene;\n"
    "uniform int layer; uniform ivec4 view;\n"
    "vec4 texel(ivec2 p){\n"
    " p=clamp(p,ivec2(0),ivec2(size)-1);\n"
    " uint mark=texelFetch(marks,p,0).r;\n"
    // The guest leaves the first column of its 3D view black.
    " if(p.x==0&&texelFetch(marks,ivec2(1,p.y),0).r==scene) mark=scene;\n"
    " bool "
    "symbol=layer!=0&&mark==255u&&all(greaterThanEqual(p,view.xy))&&all(lessThanEqual(p,view.zw));"
    "\n"
    " if((scene!=0u&&mark==scene)||symbol!=(layer==1)) return vec4(0.0);\n"
    " return vec4(texelFetch(palette,ivec2(texelFetch(pixels,p,0).r,0),0).rgb,1.0);\n"
    "}\n"
    "void main(){\n"
    " vec2 p=pos*size-0.5, base=floor(p);\n"
    " vec2 w=clamp((p-base-0.5)/max(fwidth(p),1e-4)+0.5,0.0,1.0); ivec2 i=ivec2(base);\n"
    " result=mix(mix(texel(i),texel(i+ivec2(1,0)),w.x),\n"
    "  mix(texel(i+ivec2(0,1)),texel(i+ivec2(1,1)),w.x),w.y);\n"
    " if(result.a==0.0) discard;\n"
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
    overlay_program = gl_program(false, overlay_vertex, overlay_fragment, attributes + 4);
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

static void upload(GLenum unit, GLuint id, const uint8_t *data)
{
    glActiveTexture(unit);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, VGA_WIDTH, page_height, GL_RED_INTEGER,
                    GL_UNSIGNED_BYTE, data);
}

void native_upload(const VgaPage *page)
{
    uint8_t palette[768];
    for (int i = 0; i < 768; ++i)
        palette[i] = page->dac[i] * 255u / 63;
    page_height = page->height;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    upload(GL_TEXTURE1, pixel_texture, page->pixels);
    upload(GL_TEXTURE2, mark_texture, page->marks);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, palette_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGB, GL_UNSIGNED_BYTE, palette);
}

uint8_t native_scene_id(const VgaPage *page)
{
    unsigned count[256] = {0}, best = 0;
    for (int i = 0; i < page->height * VGA_WIDTH; ++i)
        ++count[page->marks[i]];
    count[0] = 0;
    for (unsigned i = 1; i < SCENE_HUD; ++i)
        if (count[i] > count[best])
            best = i;
    return best;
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
   and distant aircraft visible. Compares the angles seen by the viewer
   with those of a VGA pixel. */
static bool thin(const ScenePoint *p, unsigned n, float focal)
{
    float normal[3] = {0}, longest = 0, distance = 1e30f;
    for (unsigned i = 0; i < n; ++i) {
        const ScenePoint *a = &p[i], *b = &p[(i + 1) % n];
        // Sum of cone sides, whose length is twice the area seen from the origin
        normal[0] += a->y * b->z - a->z * b->y;
        normal[1] += a->z * b->x - a->x * b->z;
        normal[2] += a->x * b->y - a->y * b->x;
        float dx = b->x - a->x, dy = b->y - a->y, dz = b->z - a->z;
        longest = fmaxf(longest, dx * dx + dy * dy + dz * dz);
        distance = fminf(distance, a->x * a->x + a->y * a->y + a->z * a->z);
    }
    distance = sqrtf(distance);
    longest = sqrtf(longest);
    // The part of the area facing the viewer
    float facing = fabsf(normal[0] * p->x + normal[1] * p->y + normal[2] * p->z) /
                   fmaxf(1e-6f, sqrtf(p->x * p->x + p->y * p->y + p->z * p->z));
    return facing * focal < longest * distance || longest * focal < distance;
}

static void polygon(const ScenePoint *p, const SceneCommand *c, float focal)
{
    uint8_t order[192];
    ScenePoint seen[64]; // Relative to the viewer
    for (unsigned i = 0; i < c->count; ++i)
        seen[i] = (ScenePoint){p[i].x - eye.x, p[i].y - eye.y, p[i].z - eye.z};
    if (c->count < 3 || (c->cull && backface(seen)))
        return;
    unsigned count = triangulate((const float (*)[3])p, c->count, order);
    Vertex *v = append(count);
    for (unsigned i = 0; v && i < count; ++i)
        v[i] = (Vertex){.a = p[order[i]], .color = c->color, .alpha = c->coverage / 64.f};
    if (thin(seen, c->count, focal)) {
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

void matrix_multiply(const float a[16], const float b[16], float out[16])
{
    for (int i = 0; i < 16; ++i) {
        out[i] = 0;
        for (int j = 0; j < 4; ++j)
            out[i] += a[j * 4 + i % 4] * b[i / 4 * 4 + j];
    }
}

void matrix_look(float yaw, float pitch, float out[16])
{
    const float degree = 3.14159265f / 180;
    float c = cosf(yaw * degree), s = sinf(yaw * degree);
    float d = cosf(pitch * degree), t = sinf(pitch * degree);
    const float m[] = {c, t * s, d * s, 0, 0, d, -t, 0, -s, t * c, d * c, 0, 0, 0, 0, 1};
    memcpy(out, m, sizeof m);
}

/* World axes to the guest's camera */
static void turn(const float camera[3][3], const float clip[16], float out[16])
{
    float m[16] = {[15] = 1};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[4 * i + j] = camera[i][j];
    matrix_multiply(clip, m, out);
}

void native_camera(const SceneView *view, float out[16])
{
    /* VGA pixel edges to the area. Pixel centers are at +0.5. */
    float sx = 2.f / VGA_WIDTH, sy = 2.f / page_height, near = 1;
    float x = (view->cx + .5f) * sx - 1, y = 1 - (view->cy + .5f) * sy;
    const float m[] = {view->focal * sx, 0, 0, 0, 0, -view->focal * sy, 0, 0, x, y, 1, 1, 0, 0,
                       -2 * near,        0};
    memcpy(out, m, sizeof m);
}

/* Rays through the clip space plane W = 1 */
static void unproject(const float m[16], float out[9])
{
    // Rows X, Y and W of the rotation, projection and skew
    float a[3][3];
    for (int i = 0; i < 3; ++i) {
        a[0][i] = m[4 * i];
        a[1][i] = m[4 * i + 1];
        a[2][i] = m[4 * i + 3];
    }
    float cofactor[3][3], det = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            int i1 = (i + 1) % 3, i2 = (i + 2) % 3, j1 = (j + 1) % 3, j2 = (j + 2) % 3;
            cofactor[i][j] = a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1];
        }
    for (int i = 0; i < 3; ++i)
        det += a[0][i] * cofactor[0][i];
    for (int i = 0; i < 9; ++i)
        out[i] = cofactor[i / 3][i % 3] / det;
}

static void set_projection(const float clip[16], float focal)
{
    glUseProgram(flat_program);
    glUniformMatrix4fv(glGetUniformLocation(flat_program, "projection"), 1, GL_FALSE, clip);
    /* Half the width of a VGA pixel in clip space, a little less for
       crisper lines, but at least half a pixel of the target. */
    GLint area[4];
    glGetIntegerv(GL_VIEWPORT, area);
    float size[2], ww = clip[3] * clip[3] + clip[7] * clip[7] + clip[11] * clip[11];
    for (int i = 0; i < 2; ++i) {
        // Scale of the row without the part along W, which is an offset
        const float *row = clip + i;
        float w = (row[0] * clip[3] + row[4] * clip[7] + row[8] * clip[11]) / ww, sum = 0;
        for (int j = 0; j < 3; ++j) {
            float v = row[4 * j] - w * clip[4 * j + 3];
            sum += v * v;
        }
        size[i] = fmaxf(.4f * sqrtf(sum / ww) / focal, 1.f / (area[2 + i] > 0 ? area[2 + i] : 1));
    }
    glUniform2f(glGetUniformLocation(flat_program, "pixel"), size[0], size[1]);
}

/* The point that a projection maps to X = Y = W = 0 */
static ScenePoint center(const float clip[16])
{
    float rays[9], v[3];
    unproject(clip, rays);
    for (int i = 0; i < 3; ++i)
        v[i] = -(rays[i] * clip[12] + rays[3 + i] * clip[13] + rays[6 + i] * clip[15]);
    return (ScenePoint){v[0], v[1], v[2]};
}

static void draw_horizon(const SceneHorizon *h, const float clip[16])
{
    float rays[9];
    unproject(clip, rays);
    glUseProgram(horizon_program);
    glUniformMatrix3fv(glGetUniformLocation(horizon_program, "unproject"), 1, GL_FALSE, rays);
    glUniform3f(glGetUniformLocation(horizon_program, "down"), 0, 1, 0);
    glUniform2f(glGetUniformLocation(horizon_program, "colors"), h->sky, h->ground);
    glUniform1i(glGetUniformLocation(horizon_program, "haze"), h->haze);
    glBindVertexArray(empty_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void append_command(const Scene *scene, const SceneCommand *c)
{
    if (vertex_count > VERTICES - 1024)
        flush();
    if (c->kind == SCENE_POLYGON)
        polygon(scene->points + c->first, c, scene->views[c->view].focal);
    else if (c->kind == SCENE_LINE)
        line(scene->points + c->first, c->count, c);
}

void native_scene(const Scene *scene, NativeArea area)
{
    eye = (ScenePoint){0, 0, 0};
    glViewport(area.x, area.y, area.width, area.height);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    int current = -1;
    float clip[16];
    for (unsigned i = 0; i < scene->command_count; ++i) {
        const SceneCommand *c = &scene->commands[i];
        if (c->view != current) {
            flush();
            current = c->view;
            const SceneView *view = &scene->views[current];
            float projection[16];
            native_camera(view, projection);
            turn(view->camera, projection, clip);
            set_projection(clip, view->focal);
            int left = area.width * view->left / VGA_WIDTH;
            int right = area.width * (view->right + 1) / VGA_WIDTH;
            int top = area.height * view->top / page_height;
            int bottom = area.height * (view->bottom + 1) / page_height;
            glScissor(area.x + left, area.y + area.height - bottom, right > left ? right - left : 0,
                      bottom > top ? bottom - top : 0);
        }
        if (c->kind == SCENE_HORIZON) {
            flush();
            draw_horizon(&scene->horizon[current], clip);
        } else
            append_command(scene, c);
    }
    flush();
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
}

void native_panorama(const Panorama *p, const float clip[16])
{
    const Scene *front = p->scene[0];
    if (!front->view_count)
        return;
    float all[16];
    turn(p->camera, clip, all);
    eye = center(all);
    draw_horizon(&front->horizon[0], all);
    glEnable(GL_BLEND);
    glEnable(GL_CLIP_DISTANCE0);
    glEnable(GL_CLIP_DISTANCE1);
    for (int i = 0; i < PANORAMA_FACES; ++i) {
        const Scene *scene = p->scene[i];
        if (!scene->view_count)
            continue;
        const SceneView *view = &scene->views[0];
        set_projection(all, view->focal);
        // Horizontal components of the direction ahead
        glUniform2f(glGetUniformLocation(flat_program, "heading"), view->camera[0][2],
                    view->camera[2][2]);
        for (unsigned j = 0; j < scene->command_count; ++j)
            append_command(scene, &scene->commands[j]);
        flush();
    }
    glDisable(GL_CLIP_DISTANCE0);
    glDisable(GL_CLIP_DISTANCE1);
    glDisable(GL_BLEND);
}

static void draw_layer(NativeLayer layer, uint8_t scene, const SceneView *view,
                       const float place[16])
{
    glUseProgram(overlay_program);
    glUniform2f(glGetUniformLocation(overlay_program, "size"), VGA_WIDTH, page_height);
    glUniform1ui(glGetUniformLocation(overlay_program, "scene"), scene);
    glUniform1i(glGetUniformLocation(overlay_program, "layer"), layer);
    if (view)
        glUniform4i(glGetUniformLocation(overlay_program, "view"), view->left, view->top,
                    view->right, view->bottom);
    glUniformMatrix4fv(glGetUniformLocation(overlay_program, "place"), 1, GL_FALSE, place);
    glBindVertexArray(empty_vao);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_BLEND);
}

void native_overlay(uint8_t scene, NativeArea area)
{
    static const float screen[] = {2, 0, 0, 0, 0, -2, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
    glViewport(area.x, area.y, area.width, area.height);
    draw_layer(NATIVE_ALL, scene, NULL, screen);
}

void native_layer(NativeLayer layer, uint8_t scene, const SceneView *view, float distance,
                  const float clip[16])
{
    // Page coordinates from zero to one, then a plane in camera space
    float unit = distance / view->focal, all[16];
    const float plane[] = {VGA_WIDTH * unit,
                           0,
                           0,
                           0,
                           0,
                           page_height * unit,
                           0,
                           0,
                           0,
                           0,
                           1,
                           0,
                           -(view->cx + .5f) * unit,
                           -(view->cy + .5f) * unit,
                           distance,
                           1};
    matrix_multiply(clip, plane, all);
    draw_layer(layer, scene, view, all);
}
