/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "vr.h"
#include "native.h"

#include <dlfcn.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <epoxy/glx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XR_USE_GRAPHICS_API_OPENGL
#define XR_USE_PLATFORM_XLIB
#define XR_USE_PLATFORM_EGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

enum { EYES = 2, IMAGES = 8, SAMPLES = 4 };

typedef struct {
    XrSwapchain swapchain;
    XrSwapchainImageOpenGLKHR images[IMAGES];
    int width, height;
    GLuint color, multisampled, resolved; // Renderbuffer and framebuffers
} Eye;

struct Vr {
    SDL_Window *window;
    SDL_GLContext context;
    void *native; // The same context behind SDL
    bool egl;
    XrInstance instance;
    XrSystemId system;
    XrSession session;
    XrSpace local, head;
    Eye eyes[EYES];
    XrPosef seat; // In local space
    bool running, lost, recenter, drawn;
};

static bool check(Vr *vr, XrResult result, const char *what)
{
    if (XR_SUCCEEDED(result))
        return true;
    char name[XR_MAX_RESULT_STRING_SIZE] = "";
    if (!vr->instance || XR_FAILED(xrResultToString(vr->instance, result, name)))
        snprintf(name, sizeof name, "error %d", result);
    return SDL_SetError("%s: %s", what, name);
}

static void *native_context(const Vr *vr)
{
    return vr->egl ? (void *)eglGetCurrentContext() : (void *)glXGetCurrentContext();
}

/* Runtimes may leave another context current. SDL would not notice. */
static void keep_context(Vr *vr)
{
    if (native_context(vr) == vr->native)
        return;
    SDL_GL_MakeCurrent(vr->window, NULL);
    SDL_GL_MakeCurrent(vr->window, vr->context);
}

/* SteamVR's runtime finds these only by name, which fails on NixOS. A
   library that is already loaded satisfies it. The Nix package has them
   in its RUNPATH. Elsewhere a failure is harmless. */
static void load_runtime_libraries(void)
{
    static const char *const names[] = {"libuuid.so.1", "libGL.so.1", "libEGL.so.1",
                                        "libvulkan.so.1"};
    for (size_t i = 0; i < SDL_arraysize(names); ++i)
        dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
}

static bool has_extension(const char *name)
{
    uint32_t count = 0;
    if (XR_FAILED(xrEnumerateInstanceExtensionProperties(NULL, 0, &count, NULL)))
        return false;
    XrExtensionProperties *list = calloc(count, sizeof *list);
    bool found = false;
    for (uint32_t i = 0; list && i < count; ++i)
        list[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    if (list && XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(NULL, count, &count, list)))
        for (uint32_t i = 0; i < count; ++i)
            found |= !strcmp(list[i].extensionName, name);
    free(list);
    return found;
}

static bool create_session(Vr *vr, bool egl)
{
    PFN_xrGetOpenGLGraphicsRequirementsKHR requirements;
    XrGraphicsRequirementsOpenGLKHR range = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
    if (!check(vr,
               xrGetInstanceProcAddr(vr->instance, "xrGetOpenGLGraphicsRequirementsKHR",
                                     (PFN_xrVoidFunction *)&requirements),
               "OpenXR has no OpenGL") ||
        !check(vr, requirements(vr->instance, vr->system, &range), "OpenGL requirements"))
        return false;

    XrGraphicsBindingEGLMNDX egl_binding = {.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX};
    XrGraphicsBindingOpenGLXlibKHR x11_binding = {.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR};
    XrSessionCreateInfo info = {.type = XR_TYPE_SESSION_CREATE_INFO, .systemId = vr->system};
    if (egl) {
        egl_binding.getProcAddress = (PFN_xrEglGetProcAddressMNDX)eglGetProcAddress;
        egl_binding.display = eglGetCurrentDisplay();
        egl_binding.config = SDL_EGL_GetCurrentConfig();
        egl_binding.context = eglGetCurrentContext();
        info.next = &egl_binding;
    } else {
        Display *display = glXGetCurrentDisplay();
        GLXContext context = glXGetCurrentContext();
        int id = 0, count = 0, visual = 0;
        glXQueryContext(display, context, GLX_FBCONFIG_ID, &id);
        const int wanted[] = {GLX_FBCONFIG_ID, id, None};
        GLXFBConfig *configs = glXChooseFBConfig(display, DefaultScreen(display), wanted, &count);
        if (!configs || !count)
            return SDL_SetError("Cannot find the GLX configuration");
        glXGetFBConfigAttrib(display, *configs, GLX_VISUAL_ID, &visual);
        x11_binding.xDisplay = display;
        x11_binding.visualid = visual;
        x11_binding.glxFBConfig = *configs;
        x11_binding.glxDrawable = glXGetCurrentDrawable();
        x11_binding.glxContext = context;
        info.next = &x11_binding;
        XFree(configs);
    }
    XrResult result = xrCreateSession(vr->instance, &info, &vr->session);
    keep_context(vr);
    return check(vr, result, "Cannot start VR");
}

static bool create_eyes(Vr *vr)
{
    const XrViewConfigurationType stereo = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    XrViewConfigurationView views[EYES] = {{.type = XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                           {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t count = 0;
    if (!check(vr,
               xrEnumerateViewConfigurationViews(vr->instance, vr->system, stereo, EYES, &count,
                                                 views),
               "Stereo views"))
        return false;
    if (count != EYES)
        return SDL_SetError("Expected two views");
    int64_t formats[64], format = 0;
    if (!check(vr, xrEnumerateSwapchainFormats(vr->session, 64, &count, formats),
               "Swapchain formats"))
        return false;
    // Palette colors are already sRGB. They are stored without conversion.
    for (uint32_t i = 0; i < count; ++i)
        if (formats[i] == GL_SRGB8_ALPHA8)
            format = formats[i];
    if (!format)
        return SDL_SetError("OpenXR has no sRGB format");
    for (int i = 0; i < EYES; ++i) {
        Eye *eye = &vr->eyes[i];
        eye->width = views[i].recommendedImageRectWidth;
        eye->height = views[i].recommendedImageRectHeight;
        const XrSwapchainCreateInfo info = {
            .type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
            .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT,
            .format = format,
            .sampleCount = 1,
            .width = eye->width,
            .height = eye->height,
            .faceCount = 1,
            .arraySize = 1,
            .mipCount = 1,
        };
        for (int j = 0; j < IMAGES; ++j)
            eye->images[j].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR;
        if (!check(vr, xrCreateSwapchain(vr->session, &info, &eye->swapchain), "Swapchain") ||
            !check(vr,
                   xrEnumerateSwapchainImages(eye->swapchain, IMAGES, &count,
                                              (XrSwapchainImageBaseHeader *)eye->images),
                   "Swapchain images"))
            return false;
        keep_context(vr);
        glGenRenderbuffers(1, &eye->color);
        glBindRenderbuffer(GL_RENDERBUFFER, eye->color);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, SAMPLES, format, eye->width, eye->height);
        glGenFramebuffers(1, &eye->multisampled);
        glGenFramebuffers(1, &eye->resolved);
        glBindFramebuffer(GL_FRAMEBUFFER, eye->multisampled);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                                  eye->color);
        bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!ok)
            return SDL_SetError("Incomplete framebuffer for VR");
    }
    return true;
}

Vr *vr_create(SDL_Window *window)
{
    Vr *vr = calloc(1, sizeof *vr);
    if (!vr)
        return NULL;
    vr->window = window;
    vr->context = SDL_GL_GetCurrentContext();
    vr->egl = SDL_EGL_GetCurrentDisplay() != NULL;
    vr->native = native_context(vr);
    vr->seat.orientation.w = 1; // The runtime's own origin and heading
    bool egl = vr->egl;
    load_runtime_libraries();
    if (!has_extension(XR_KHR_OPENGL_ENABLE_EXTENSION_NAME)) {
        SDL_SetError("No OpenXR runtime with OpenGL support");
        goto error;
    }
    if (egl && !has_extension(XR_MNDX_EGL_ENABLE_EXTENSION_NAME)) {
        SDL_SetError("This OpenXR runtime needs SDL_VIDEO_DRIVER=x11 and GLX");
        goto error;
    }
    const char *extensions[] = {XR_KHR_OPENGL_ENABLE_EXTENSION_NAME,
                                XR_MNDX_EGL_ENABLE_EXTENSION_NAME};
    const XrInstanceCreateInfo info = {
        .type = XR_TYPE_INSTANCE_CREATE_INFO,
        .applicationInfo = {.applicationName = "Falcon 3.0 Gold",
                            .engineName = "falcon-port",
                            .apiVersion = XR_API_VERSION_1_0},
        .enabledExtensionCount = egl ? 2 : 1,
        .enabledExtensionNames = extensions,
    };
    const XrSystemGetInfo headset = {.type = XR_TYPE_SYSTEM_GET_INFO,
                                     .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrReferenceSpaceCreateInfo space = {.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
                                        .referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL,
                                        .poseInReferenceSpace = {.orientation = {0, 0, 0, 1}}};
    if (!check(vr, xrCreateInstance(&info, &vr->instance), "Cannot connect to OpenXR") ||
        !check(vr, xrGetSystem(vr->instance, &headset, &vr->system), "No headset") ||
        !create_session(vr, egl) ||
        !check(vr, xrCreateReferenceSpace(vr->session, &space, &vr->local), "Tracking space"))
        goto error;
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (!check(vr, xrCreateReferenceSpace(vr->session, &space, &vr->head), "Head space") ||
        !create_eyes(vr))
        goto error;
    return vr;
error:
    vr_destroy(vr);
    return NULL;
}

void vr_destroy(Vr *vr)
{
    if (!vr)
        return;
    for (int i = 0; i < EYES; ++i) {
        Eye *eye = &vr->eyes[i];
        if (eye->color) {
            glDeleteFramebuffers(1, &eye->multisampled);
            glDeleteFramebuffers(1, &eye->resolved);
            glDeleteRenderbuffers(1, &eye->color);
        }
    }
    if (vr->instance) // Includes the session, its spaces and swapchains
        xrDestroyInstance(vr->instance);
    free(vr);
}

static void handle_events(Vr *vr)
{
    XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(vr->instance, &event) == XR_SUCCESS) {
        if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
            vr->lost = true;
        else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING)
            vr->seat = (XrPosef){.orientation = {0, 0, 0, 1}}; // Recentered by the runtime
        else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const XrEventDataSessionStateChanged *change = (const void *)&event;
            switch (change->state) {
            case XR_SESSION_STATE_READY: {
                const XrSessionBeginInfo info = {.type = XR_TYPE_SESSION_BEGIN_INFO,
                                                 .primaryViewConfigurationType =
                                                     XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
                vr->running = check(vr, xrBeginSession(vr->session, &info), "Begin session");
                vr->lost |= !vr->running;
                break;
            }
            case XR_SESSION_STATE_STOPPING:
                vr->running = false;
                xrEndSession(vr->session);
                break;
            case XR_SESSION_STATE_EXITING:
            case XR_SESSION_STATE_LOSS_PENDING:
                vr->lost = true;
                break;
            default:
                break;
            }
        }
        event = (XrEventDataBuffer){.type = XR_TYPE_EVENT_DATA_BUFFER};
    }
}

/* Column-major rotation and translation */
static void pose_matrix(const XrPosef *pose, float out[16])
{
    const XrQuaternionf q = pose->orientation;
    const float m[] = {1 - 2 * (q.y * q.y + q.z * q.z),
                       2 * (q.x * q.y + q.w * q.z),
                       2 * (q.x * q.z - q.w * q.y),
                       0,
                       2 * (q.x * q.y - q.w * q.z),
                       1 - 2 * (q.x * q.x + q.z * q.z),
                       2 * (q.y * q.z + q.w * q.x),
                       0,
                       2 * (q.x * q.z + q.w * q.y),
                       2 * (q.y * q.z - q.w * q.x),
                       1 - 2 * (q.x * q.x + q.y * q.y),
                       0,
                       pose->position.x,
                       pose->position.y,
                       pose->position.z,
                       1};
    memcpy(out, m, sizeof m);
}

static void invert(const float m[16], float out[16])
{
    memset(out, 0, 16 * sizeof *out);
    out[15] = 1;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            out[4 * i + j] = m[4 * j + i];
            out[12 + i] -= m[4 * i + j] * m[12 + j];
        }
}

static void eye_matrix(const Vr *vr, const XrView *view, float out[16])
{
    float left = tanf(view->fov.angleLeft), right = tanf(view->fov.angleRight);
    float up = tanf(view->fov.angleUp), down = tanf(view->fov.angleDown), near = .05f;
    // The far plane is at infinity.
    const float projection[] = {2 / (right - left),
                                0,
                                0,
                                0,
                                0,
                                2 / (up - down),
                                0,
                                0,
                                (right + left) / (right - left),
                                (up + down) / (up - down),
                                -1,
                                -1,
                                0,
                                0,
                                -2 * near,
                                0};
    // OpenXR has Y up and looks along negative Z.
    static const float axes[] = {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1};
    float eye[16], inverse[16], seat[16], a[16], b[16];
    pose_matrix(&view->pose, eye);
    invert(eye, inverse);
    pose_matrix(&vr->seat, seat);
    matrix_multiply(projection, inverse, a);
    matrix_multiply(a, seat, b);
    matrix_multiply(b, axes, out);
}

static void update_seat(Vr *vr, XrTime time)
{
    XrSpaceLocation at = {.type = XR_TYPE_SPACE_LOCATION};
    const XrSpaceLocationFlags valid =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (XR_FAILED(xrLocateSpace(vr->head, vr->local, time, &at)) ||
        (at.locationFlags & valid) != valid)
        return;
    // Keep the horizon of the room: only take the heading.
    float m[16];
    pose_matrix(&at.pose, m);
    float yaw = atan2f(m[8], m[10]);
    vr->seat = (XrPosef){{0, sinf(yaw / 2), 0, cosf(yaw / 2)}, at.pose.position};
    vr->recenter = false;
}

static bool draw_eye(Vr *vr, Eye *eye, const XrView *view, VrDraw draw, void *user)
{
    const XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    const XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,
                                           .timeout = XR_INFINITE_DURATION};
    const XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    uint32_t index;
    if (!check(vr, xrAcquireSwapchainImage(eye->swapchain, &acquire, &index), "Acquire image") ||
        !check(vr, xrWaitSwapchainImage(eye->swapchain, &wait), "Wait for image"))
        return false;
    keep_context(vr);
    glBindFramebuffer(GL_FRAMEBUFFER, eye->multisampled);
    glViewport(0, 0, eye->width, eye->height);
    float clip[16];
    eye_matrix(vr, view, clip);
    draw(user, clip);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, eye->multisampled);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, eye->resolved);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           eye->images[index].image, 0);
    glBlitFramebuffer(0, 0, eye->width, eye->height, 0, 0, eye->width, eye->height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    return check(vr, xrReleaseSwapchainImage(eye->swapchain, &release), "Release image");
}

VrResult vr_frame(Vr *vr, VrDraw draw, void *user)
{
    handle_events(vr);
    if (vr->lost) {
        SDL_SetError("The OpenXR session ended");
        return VR_LOST;
    }
    if (!vr->running)
        return VR_IDLE;
    XrFrameState state = {.type = XR_TYPE_FRAME_STATE};
    if (!check(vr, xrWaitFrame(vr->session, NULL, &state), "Wait for frame") ||
        !check(vr, xrBeginFrame(vr->session, NULL), "Begin frame"))
        return VR_LOST;
    if (vr->recenter)
        update_seat(vr, state.predictedDisplayTime);

    XrView views[EYES] = {{.type = XR_TYPE_VIEW}, {.type = XR_TYPE_VIEW}};
    XrViewState flags = {.type = XR_TYPE_VIEW_STATE};
    const XrViewLocateInfo locate = {.type = XR_TYPE_VIEW_LOCATE_INFO,
                                     .viewConfigurationType =
                                         XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                     .displayTime = state.predictedDisplayTime,
                                     .space = vr->local};
    uint32_t count = 0;
    bool visible = state.shouldRender &&
                   XR_SUCCEEDED(xrLocateViews(vr->session, &locate, &flags, EYES, &count, views)) &&
                   count == EYES && (flags.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);
    XrCompositionLayerProjectionView parts[EYES];
    for (int i = 0; visible && i < EYES; ++i) {
        Eye *eye = &vr->eyes[i];
        if (!draw_eye(vr, eye, &views[i], draw, user))
            return VR_LOST;
        parts[i] = (XrCompositionLayerProjectionView){
            .type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
            .pose = views[i].pose,
            .fov = views[i].fov,
            .subImage = {.swapchain = eye->swapchain,
                         .imageRect = {.extent = {eye->width, eye->height}}}};
    }
    vr->drawn |= visible;
    const XrCompositionLayerProjection layer = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION,
                                                .space = vr->local,
                                                .viewCount = EYES,
                                                .views = parts};
    const XrCompositionLayerBaseHeader *layers[] = {(const void *)&layer};
    const XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO,
                                .displayTime = state.predictedDisplayTime,
                                .environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE,
                                .layerCount = visible,
                                .layers = layers};
    XrResult result = xrEndFrame(vr->session, &end);
    keep_context(vr);
    if (!check(vr, result, "End frame"))
        return VR_LOST;
    return visible ? VR_FRAME : VR_HIDDEN;
}

void vr_recenter(Vr *vr)
{
    vr->recenter = true;
}

void vr_mirror(Vr *vr, int width, int height)
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!vr->drawn)
        return;
    // A multisampled source has to resolve into the same size first.
    // The attached swapchain image belongs to the runtime by now.
    const Eye *eye = &vr->eyes[0];
    static GLuint buffer, color;
    if (!buffer) {
        glGenFramebuffers(1, &buffer);
        glGenRenderbuffers(1, &color);
        glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_SRGB8_ALPHA8, eye->width, eye->height);
        glBindFramebuffer(GL_FRAMEBUFFER, buffer);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, eye->multisampled);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, buffer);
    glBlitFramebuffer(0, 0, eye->width, eye->height, 0, 0, eye->width, eye->height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, buffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    float scale = fminf((float)width / eye->width, (float)height / eye->height);
    int w = eye->width * scale, h = eye->height * scale;
    int x = (width - w) / 2, y = (height - h) / 2;
    glBlitFramebuffer(0, 0, eye->width, eye->height, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
