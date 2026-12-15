#pragma once

#include <EGL/egl.h>
#include <nj2me/nj_gfx_gles2.h>

typedef struct M3gGpu {
    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
    nj_gles2 *backend;
} M3gGpu;

static int m3g_current(void *ud) {
    return eglGetCurrentContext() == ((M3gGpu *)ud)->context;
}

// The LCDUI thread detaches at the frame boundary. Lifecycle/restore may
// destroy the VM on another thread, without taking over its EGL context.
static void m3g_destroy(Runtime *rt) {
    M3gGpu *g = rt->gpu;
    if (!g) return;
    if (g->context) {
        if (m3g_current(g))
            eglMakeCurrent(g->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(g->display, g->context);
    }
    if (g->backend) {
        nj_gles2_stats stats;
        nj_gles2_get_stats(g->backend, &stats);
        __android_log_print(ANDROID_LOG_INFO, "J2meVm", "M3G GLES triangles=%llu batches=%llu declines=%llu",
                            (unsigned long long)stats.triangles, (unsigned long long)stats.batches,
                            (unsigned long long)stats.declines);
        nj_gles2_abandon(g->backend);
    }
    if (g->surface) eglDestroySurface(g->display, g->surface);
    if (g->display) eglTerminate(g->display);
    free(g);
    rt->gpu = NULL;
}

static int m3g_open(M3gGpu *g) {
    const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                            EGL_OPENGL_ES2_BIT, EGL_NONE};
    const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLConfig config;
    EGLint count;
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(d, NULL, NULL)) return 0;
    g->display = d;
    if (!eglChooseConfig(d, attrs, &config, 1, &count) || !count) return 0;
    g->surface = eglCreatePbufferSurface(d, config, size);
    if (!g->surface) return 0;
    g->context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
    return g->context != EGL_NO_CONTEXT;
}

// Only bind the triangle backend on frames that actually draw a mesh.
// NanoJ2ME journals compatible packets and replays declined lists in software.
void android_m3g_begin(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (rt->gpu_disabled || !rt->rendering || eglGetCurrentContext() != EGL_NO_CONTEXT) return;
    M3gGpu *g = rt->gpu;
    if (!g) {
        rt->gpu = g = calloc(1, sizeof(*g));
        if (!g || !m3g_open(g)) goto fail;
    }
    if (!eglMakeCurrent(g->display, g->surface, g->surface, g->context)) goto fail;
    if (!g->backend) {
        nj_gles2_config config = {.is_current = m3g_current, .ud = g};
        g->backend = nj_gles2_create(&config);
        if (!g->backend) goto fail;
    }
    nj_port *p = &rt->port;
    // Intermediate flushes export colour and depth for software draws.
    p->gfx_triangles = nj_gles2_triangles;
    p->gfx_triangles_ud = g->backend;
    p->gfx_triangles_list = nj_gles2_triangles_list;
    p->gfx_triangles_list_ud = g->backend;
    p->gfx_triangles_list_trusted = nj_gles2_triangles_list_trusted;
    p->gfx_triangles_list_trusted_ud = g->backend;
    p->gfx_triangles_end = nj_gles2_triangles_end;
    p->gfx_triangles_abort = nj_gles2_triangles_abort;
    p->gfx_triangles_session_ud = g->backend;
    return;
fail:
    __android_log_write(ANDROID_LOG_WARN, "J2meVm", "M3G GLES unavailable, using software");
    m3g_destroy(rt);
    rt->gpu_disabled = 1;
}

int android_last_begin(void *ud, const nj_gfx_triangles_session *session);
int android_last_list(void *ud, const nj_gfx_triangles_list *list, nj_u4 *submitted);

void android_m3g_release(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (!rt->port.gfx_triangles_list) return;
    // Only releaseTarget opens a resident session. The journal keeps the
    // packets for replay until a CPU observer or m3g_end needs the pixels.
    rt->port.gfx_triangles_begin = android_last_begin;
    rt->port.gfx_triangles_list_trusted = android_last_list;
    nj_m3g_pump(vm);
    rt->port.gfx_triangles_begin = NULL;
    rt->port.gfx_triangles_list_trusted = nj_gles2_triangles_list_trusted;
}

static void m3g_end(Runtime *rt) {
    nj_port *p = &rt->port;
    if (!p->gfx_triangles) return;
    nj_m3g_flush(rt->vm);
    p->gfx_triangles = NULL;
    p->gfx_triangles_list = NULL;
    p->gfx_triangles_list_trusted = NULL;
    p->gfx_triangles_end = NULL;
    p->gfx_triangles_abort = NULL;
    eglMakeCurrent(rt->gpu->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}
