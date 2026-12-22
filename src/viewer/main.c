/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "render.h"
#include "trace.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PLAYER = 2 };
static const char *files[] = {"OBJECTS",     "SOBJECTS",     [PLAYER] = "FALCOBJ.BIN",
                              "FSXOBJ.BIN",  "HORNOBJ.BIN",  "HORNYBJ.BIN",
                              "FULCOBJ.BIN", "JFULCOBJ.BIN", "MAPOBJ",
                              "MANOBJ",      "MAJOBJ",       "MABOBJ"};

typedef struct {
    const char *dir, *snapshot, *trace;
    PlayerDraw *draws;
    unsigned draw_count, draw_index;
    unsigned file, index, level, pose;
    bool es, list, highlight_visible;
    ModelArchive archive;
    Model model;
    ModelMesh mesh;
    View view;
    uint8_t palette[768];
} Viewer;

static uint8_t *load(const Viewer *v, const char *file, size_t *size)
{
    char *path;
    if (SDL_asprintf(&path, "%s/%s", v->dir, file) < 0)
        return NULL;
    uint8_t *bytes = SDL_LoadFile(path, size);
    SDL_free(path);
    return bytes;
}

static bool open_archive(Viewer *v)
{
    size_t size;
    const char *name = files[v->file];
    uint8_t *bytes = load(v, name, &size);
    if (!bytes)
        return false;
    ModelArchive a;
    if (!model_archive(&a, bytes, size, strstr(name, ".BIN") != NULL)) {
        SDL_free(bytes);
        return SDL_SetError("Invalid archive header or record sizes in %s", name);
    }
    SDL_free((void *)v->archive.data);
    v->archive = a;
    return true;
}

static bool select_model(Viewer *v, unsigned index, unsigned level, unsigned pose)
{
    Model m;
    if (!model_open(&m, &v->archive, index))
        return SDL_SetError("Missing or invalid model %s #%u", files[v->file], index);
    if ((level && level >= m.count) || (pose && (!m.count || pose >= m.levels[level].poses)))
        return SDL_SetError("Invalid level or pose for model #%u", index);
    v->index = index;
    v->model = m;
    v->level = level;
    v->pose = pose;
    v->view.pan_x = v->view.pan_y = 0;
    v->view.zoom = 1;
    v->view.highlight = 0;
    view_fit(&v->view, &m, level);
    return true;
}

static bool list_models(Viewer *v)
{
    printf("%s   %u entries\n", files[v->file], v->archive.count);
    bool ok = true;
    for (unsigned i = 0; i < v->archive.count; ++i) {
        Model m;
        if (!model_open(&m, &v->archive, i))
            return SDL_SetError("Invalid model #%u", i);
        printf("%3u  %-8s", i, m.name);
        if (!m.count)
            printf("  no mesh");
        for (unsigned j = 0; j < m.count; ++j) {
            const ModelLevel *l = &m.levels[j];
            bool valid = true, empty = true;
            for (unsigned p = 0; p < l->poses && valid; ++p)
                for (unsigned o = 0; o < 8 && valid; ++o) {
                    valid = model_decode(&v->mesh, &m, j, p, o);
                    empty = empty && !v->mesh.primitive_count;
                }
            printf("  L%u @%04x dist=%u poses=%u", j, l->offset, l->distance, l->poses);
            if (!valid) {
                printf(" INVALID");
                ok = false;
            } else if (empty)
                printf(" empty");
        }
        putchar('\n');
    }
    return ok || SDL_SetError("One or more mesh levels failed validation");
}

static void reset(View *v)
{
    v->highlight = 0;
    v->yaw = 1.02f;
    v->pitch = .53f;
    v->zoom = 1;
    v->pan_x = v->pan_y = 0;
}

static void select_draw(Viewer *v, unsigned index)
{
    v->draw_index = index;
    const PlayerDraw *d = &v->draws[index];
    v->level = d->level;
    v->pose = d->pose;
    v->view.camera = &d->camera;
    v->view.highlight = 0;
}

static unsigned octant(const Viewer *v)
{
    return v->view.camera ? v->draws[v->draw_index].octant : view_octant(&v->view);
}

static int first_row(const Viewer *v)
{
    int rows = (v->view.height - TOP - FOOT) / ROW;
    int selected = v->trace ? v->draw_index : v->index;
    int count = v->trace ? v->draw_count : v->archive.count;
    return SDL_clamp(selected - rows / 2, 0, SDL_max(0, count - rows));
}

static bool packet_view(const Viewer *v)
{
    return v->trace && v->draws[v->draw_index].packets && v->view.style == PALETTE;
}

static void overlay(const Viewer *v, const char *message)
{
    const unsigned amber = 0xffbc59, text = 0xe0ebf4, muted = 0x94aabd, cyan = 0x72d9df;
    const char *styles[] = {"LIT", "PALETTE", "EDGES", "WIRE"};
    const View *view = &v->view;
    int w = view->width, h = view->height, x = SIDEBAR + 22;
    rect(0, 0, w, TOP, 0x141e28);
    rect(0, h - FOOT, w, FOOT, 0x141e28);
    rect(0, 0, SIDEBAR, h - FOOT, 0x101822);
    rect(SIDEBAR - 1, 0, 1, h - FOOT, 0x344351);
    rect(0, TOP - 1, w, 1, 0x344351);
    rect(0, h - FOOT, w, 1, 0x344351);
    label(16, 14, amber, "%s", files[v->file]);
    if (v->trace)
        label(16, 40, cyan, "DRAW %u / %u", v->draw_index, v->draw_count - 1);
    else
        label(16, 40, muted, "TAB   Archive %u/%zu", v->file + 1, SDL_arraysize(files));
    int first = first_row(v);
    int count = v->trace ? v->draw_count : v->archive.count;
    for (int y = TOP, i = first; y + ROW <= h - FOOT && i < count; y += ROW, ++i) {
        Model m;
        bool active = (unsigned)i == (v->trace ? v->draw_index : v->index);
        if (active) {
            rect(0, y, SIDEBAR - 1, ROW, 0x3c3225);
            rect(0, y, 3, ROW, amber);
        }
        if (v->trace) {
            const PlayerDraw *d = &v->draws[i];
            label(16, y + 3, active ? amber : text, "%5d  L%u  P%u  V%u", i, d->level, d->pose,
                  d->octant);
            continue;
        }
        bool valid = model_open(&m, &v->archive, i);
        label(16, y + 3, active ? amber : muted, "%03d", i);
        label(64, y + 3, active ? amber : text, "%s",
              !valid    ? "invalid"
              : *m.name ? m.name
              : m.count ? "mesh"
                        : "-");
    }
    label(x, 14, text, "%03u  %s", v->index, *v->model.name ? v->model.name : "Unnamed");
    if (v->model.count) {
        const ModelLevel *l = &v->model.levels[v->level];
        label(x + 144, 14, cyan, "LOD %u", v->level);
        if (l->poses > 1)
            label(x + 225, 14, cyan, "POSE %u", v->pose);
        if (v->trace)
            label(x + 315, 14, muted, "RANGE %u", v->draws[v->draw_index].range);
        else if (l->distance != 65535)
            label(x + 315, 14, muted, "RANGE %u", l->distance);
        label(x, 40, muted, "@%04X  TYPE %02X  VIEW %u", v->trace ? v->mesh.descriptor : l->offset,
              l->type, octant(v));
        if (!message)
            label(x + 244, 40, muted, "%u vertices   %u primitives", v->mesh.point_count,
                  v->mesh.primitive_count);
    }
    label(w - 164, 14, amber, "%7s   %s", packet_view(v) ? "DOS" : styles[view->style],
          v->es ? "GLES 2" : "GL 3.3");
    if (v->trace) {
        label(16, h - FOOT + 6, text,
              "Left/Right  Draw    PgUp/PgDn  Step 10    W  Style    ,/.  Inspect    H  Hide UI");
        label(16, h - FOOT + 28, muted,
              packet_view(v)
                  ? "Right drag  Pan    Wheel  Zoom    R  Reset    DOS clipping, order and palette"
                  : "Right drag  Pan    Wheel  Zoom    R  Reset    Verified DOS player trace");
    } else {
        label(16, h - FOOT + 6, text,
              "Up/Down  Model    Left/Right  LOD    Space  Pose    W  Style    ,/.  Inspect    H  "
              "Hide "
              "UI");
        label(16, h - FOOT + 28, muted,
              "Drag  Orbit       Right drag  Pan    Wheel  Zoom    R  Reset    1/2/3  "
              "Front/Side/Top");
    }
    if (message)
        label(x, TOP + 24, amber, "%s", message);
    else if (view->highlight) {
        const ModelPrimitive *p = &v->mesh.primitives[view->highlight - 1];
        rect(x - 6, h - FOOT - 44, packet_view(v) ? 626 : 496, 30, 0x101822);
        label(x, h - FOOT - 39, amber, "#%03u   @%04X   FLAGS %04X   COLOR %04X   %u vertices",
              view->highlight - 1, p->offset, p->flags, p->color, p->count);
        if (packet_view(v)) {
            if (v->highlight_visible)
                label(x + 493, h - FOOT - 39, cyan, "DAC %02X",
                      v->draws[v->draw_index].paint.map[p->color & 255]);
            else
                label(x + 493, h - FOOT - 39, muted, "REJECTED");
        }
    }
}

static bool draw(Viewer *v)
{
    const char *message = NULL;
    if (!v->model.count)
        message = "No mesh in this record";
    else if (!model_decode(&v->mesh, &v->model, v->level, v->pose, octant(v)))
        message = "Invalid mesh data for this level";
    else if (!v->mesh.primitive_count)
        message = "Empty draw list";
    if (message && v->snapshot)
        return SDL_SetError("%s #%u LOD %u: %s", files[v->file], v->index, v->level, message);
    if (message || v->view.highlight > v->mesh.primitive_count)
        v->view.highlight = 0;
    ModelProjection points[512];
    if (!message && v->view.camera) {
        for (unsigned i = 0; i < v->mesh.point_count; ++i) {
            ModelProjection p =
                model_project(v->view.camera, v->mesh.points[i], v->mesh.directional && i < 4);
            points[i] = p;
            v->mesh.points[i] = (ModelPoint){p.xyz[0], p.xyz[1], p.xyz[2]};
        }
    }
    render_begin(&v->view);
    if (!message && packet_view(v)) {
        const PlayerDraw *d = &v->draws[v->draw_index];
        if (!render_packets(&v->view, &v->mesh, points, &d->paint, &v->highlight_visible))
            return SDL_SetError("Cannot clip player draw %u", v->draw_index);
    } else if (!message)
        render_mesh(&v->view, &v->mesh, v->palette);
    if (!v->view.hide_ui || message)
        overlay(v, message);
    return render_end(&v->view, v->snapshot);
}

static bool key(Viewer *v, SDL_Keycode code)
{
    View *view = &v->view;
    unsigned count = v->archive.count;
    if (v->trace) {
        switch (code) {
        case SDLK_LEFT:
        case SDLK_PAGEUP: {
            unsigned step = code == SDLK_LEFT ? 1 : 10;
            select_draw(v, v->draw_index > step ? v->draw_index - step : 0);
            return true;
        }
        case SDLK_RIGHT:
        case SDLK_PAGEDOWN:
            select_draw(v,
                        SDL_min(v->draw_index + (code == SDLK_RIGHT ? 1 : 10), v->draw_count - 1));
            return true;
        case SDLK_COMMA:
        case SDLK_PERIOD:
        case SDLK_H:
        case SDLK_W:
        case SDLK_R:
            break;
        default:
            return true;
        }
    }
    switch (code) {
    case SDLK_TAB:
        v->file = (v->file + 1) % SDL_arraysize(files);
        return open_archive(v) && select_model(v, 0, 0, 0);
    case SDLK_UP:
        return select_model(v, (v->index + count - 1) % count, 0, 0);
    case SDLK_DOWN:
        return select_model(v, (v->index + 1) % count, 0, 0);
    case SDLK_LEFT:
    case SDLK_RIGHT:
        if (v->model.count) {
            unsigned n = v->model.count;
            v->level = (v->level + (code == SDLK_LEFT ? n - 1 : 1)) % n;
            v->pose = 0;
            view->highlight = 0;
            view_fit(view, &v->model, v->level);
        }
        break;
    case SDLK_SPACE:
        if (v->model.count)
            v->pose = (v->pose + 1) % v->model.levels[v->level].poses;
        break;
    case SDLK_COMMA:
    case SDLK_PERIOD: {
        unsigned n = v->mesh.primitive_count + 1;
        view->highlight = (view->highlight + (code == SDLK_COMMA ? n - 1 : 1)) % n;
        break;
    }
    case SDLK_H:
        view->hide_ui = !view->hide_ui;
        break;
    case SDLK_W:
        view->style = (view->style + 1) % STYLE_COUNT;
        break;
    case SDLK_R:
        reset(view);
        break;
    case SDLK_1:
        view->yaw = view->pitch = 0;
        break;
    case SDLK_2:
        view->yaw = 1.57079633f;
        view->pitch = 0;
        break;
    case SDLK_3:
        view->yaw = 0;
        view->pitch = 1.57079633f;
        break;
    }
    return true;
}

static bool run(Viewer *v, SDL_Window *window)
{
    View *view = &v->view;
    SDL_Event e;
    do {
        if (!SDL_GetWindowSizeInPixels(window, &view->width, &view->height))
            return false;
        float density = SDL_GetWindowPixelDensity(window);
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT ||
                (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE))
                return true;
            if (e.type == SDL_EVENT_KEY_DOWN && !key(v, e.key.key))
                return false;
            if (e.type == SDL_EVENT_MOUSE_WHEEL)
                view->zoom = SDL_clamp(view->zoom * powf(1.13f, e.wheel.y), .1f, 30.f);
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !view->hide_ui &&
                e.button.x * density < SIDEBAR && e.button.y * density >= TOP) {
                int row = (e.button.y * density - TOP) / ROW;
                unsigned i = first_row(v) + row;
                if (row < (view->height - TOP - FOOT) / ROW) {
                    if (v->trace && i < v->draw_count)
                        select_draw(v, i);
                    else if (!v->trace && i < v->archive.count && !select_model(v, i, 0, 0))
                        return false;
                }
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION) {
                if (!v->trace && (e.motion.state & SDL_BUTTON_LMASK)) {
                    view->yaw -= e.motion.xrel * .01f;
                    view->pitch =
                        SDL_clamp(view->pitch + e.motion.yrel * .01f, -1.57079633f, 1.57079633f);
                }
                if (e.motion.state & SDL_BUTTON_RMASK) {
                    view->pan_x += e.motion.xrel * density;
                    view->pan_y += e.motion.yrel * density;
                }
            }
        }
        if (!draw(v))
            return false;
        if (v->snapshot)
            return true;
        if (!SDL_GL_SwapWindow(window))
            return false;
    } while (SDL_WaitEvent(NULL));
    return false;
}

static bool start(Viewer *v)
{
    if (!open_archive(v))
        return false;
    if (v->list && !v->trace)
        return list_models(v);
    if (!select_model(v, v->index, v->level, v->pose))
        return false;
    if (v->trace) {
        if (!trace_load(v->trace, &v->model, &v->draws, &v->draw_count, v->list))
            return SDL_SetError("Cannot verify player trace %s", v->trace);
        if (v->list)
            return true;
        if (v->draw_index >= v->draw_count)
            return SDL_SetError("Draw %u out of range", v->draw_index);
        select_draw(v, v->draw_index);
    }
    size_t n;
    uint8_t *graph = load(v, "VGRAPH", &n);
    if (!graph)
        return false;
    bool ok = n >= 0x4f3 + sizeof(v->palette);
    if (ok)
        memcpy(v->palette, graph + 0x4f3, sizeof(v->palette));
    SDL_free(graph);
    if (!ok)
        return SDL_SetError("Truncated VGRAPH palette");
    if (!SDL_Init(SDL_INIT_VIDEO))
        return false;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        v->es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, v->es ? 2 : 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, v->es ? 0 : 3);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
    SDL_Window *window = SDL_CreateWindow("Falcon 3.0  /  Model viewer", 1152, 768,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                              (v->snapshot ? SDL_WINDOW_HIDDEN : 0));
    if (!window)
        return false;
    SDL_SetWindowMinimumSize(window, 850, 400);
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (context) {
        ok = render_init(v->es);
        if (!ok)
            SDL_SetError("Cannot initialize viewer shaders or font");
        else
            ok = run(v, window);
        render_quit();
        SDL_GL_DestroyContext(context);
    }
    SDL_DestroyWindow(window);
    return context && ok;
}

int main(int argc, char **argv)
{
    Viewer v = {.dir = "local/Falcon Gold"};
    reset(&v.view);
    const char *usage =
        "Usage: falcon-viewer [options] [GAME_DIRECTORY]\n"
        "  --archive NAME     OBJECTS (default), SOBJECTS, MAPOBJ or aircraft bundle\n"
        "  --model N --lod N --pose N    Select zero-based indices\n"
        "  --list             List and validate all poses and views without a display\n"
        "  --player-trace FILE [--draw N]   Verify and inspect captured F-16 draws\n"
        "  --gles2            Request GLES 2.0 instead of desktop OpenGL 3.3\n"
        "  --wire --palette --hide-ui    Display options\n"
        "  --snapshot PNG     Render once and exit\n";
    bool selection = false, draw_set = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--archive") && i + 1 < argc) {
            selection = true;
            const char *name = argv[++i];
            for (v.file = 0; v.file < SDL_arraysize(files); ++v.file)
                if (!strcmp(files[v.file], name))
                    break;
            if (v.file == SDL_arraysize(files))
                goto usage_error;
        } else if ((!strcmp(arg, "--model") || !strcmp(arg, "--lod") || !strcmp(arg, "--pose") ||
                    !strcmp(arg, "--draw")) &&
                   i + 1 < argc) {
            char *end;
            unsigned long n = strtoul(argv[++i], &end, 10);
            if (*end || end == argv[i] || n > 65535)
                goto usage_error;
            if (!strcmp(arg, "--draw")) {
                draw_set = true;
                v.draw_index = n;
                continue;
            }
            selection = true;
            if (!strcmp(arg, "--model"))
                v.index = n;
            else if (!strcmp(arg, "--lod"))
                v.level = n;
            else
                v.pose = n;
        } else if (!strcmp(arg, "--player-trace") && i + 1 < argc)
            v.trace = argv[++i];
        else if (!strcmp(arg, "--snapshot") && i + 1 < argc)
            v.snapshot = argv[++i];
        else if (!strcmp(arg, "--list"))
            v.list = true;
        else if (!strcmp(arg, "--gles2"))
            v.es = true;
        else if (!strcmp(arg, "--wire"))
            v.view.style = WIRE;
        else if (!strcmp(arg, "--palette"))
            v.view.style = PALETTE;
        else if (!strcmp(arg, "--hide-ui"))
            v.view.hide_ui = true;
        else if (!strcmp(arg, "--help")) {
            fputs(usage, stdout);
            return 0;
        } else if (arg[0] != '-' && i == argc - 1)
            v.dir = arg;
        else
            goto usage_error;
    }
    if ((v.list && v.snapshot) || (v.trace && selection) || (draw_set && (!v.trace || v.list)))
        goto usage_error;
    if (v.trace)
        v.file = PLAYER;
    bool success = start(&v);
    if (!success)
        fprintf(stderr, "%s\n", SDL_GetError());
    free(v.draws);
    SDL_free((void *)v.archive.data);
    SDL_Quit();
    return success ? 0 : 1;
usage_error:
    fputs(usage, stderr);
    return 2;
}
