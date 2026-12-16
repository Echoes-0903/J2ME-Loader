#pragma once

#include <EGL/egl.h>
#include "android_canvas.h"
#include <nj2me/nj_gfx_gles2.h>

typedef struct M3gGpu {
    EGLDisplay display;
    EGLContext context;
    EGLSurface surface;
    nj_gles2 *backend;
    nj_surface canvas, panel;
    int panel_active, panel_used, mascot_canvas;
    unsigned texture, frames;
    int kept, promoted, changed, presented, delivered, cpu_only, failed;
} M3gGpu;

void android_log_frames(nj_gles2 *s, unsigned frames);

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
        android_log_frames(g->backend, g->frames);
        nj_gles2_stats stats;
        nj_gles2_get_stats(g->backend, &stats);
        __android_log_print(ANDROID_LOG_INFO, "J2meVm", "M3G GLES triangles=%llu batches=%llu declines=%llu",
                            (unsigned long long)stats.triangles, (unsigned long long)stats.batches,
                            (unsigned long long)stats.declines);
        nj_gles2_abandon(g->backend);
    }
    if (g->surface) eglDestroySurface(g->display, g->surface);
    if (g->display) eglTerminate(g->display);
    free(g->panel.pixels);
    free(rt->mascot.segments);
    for (int i = 0; i < 2; ++i) free(rt->mascot.batches[i].queue);
    for (int i = 0; i < 2; ++i) free(rt->mascot.atlases[i].pixels);
    memset(&rt->mascot, 0, sizeof(rt->mascot));
    free(g);
    rt->gpu = NULL;
    rt->gpu_canvas = NULL;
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

static int bind_gpu(M3gGpu *g) {
    return m3g_current(g) || eglMakeCurrent(g->display, g->surface, g->surface, g->context);
}

// Only bind the triangle backend on frames that actually draw a mesh.
// NanoJ2ME journals compatible packets and replays declined lists in software.
void android_m3g_begin(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (rt->gpu_disabled || !rt->rendering ||
        (eglGetCurrentContext() != EGL_NO_CONTEXT && (!rt->gpu || !m3g_current(rt->gpu)))) return;
    M3gGpu *g = rt->gpu;
    if (!g) {
        rt->gpu = g = calloc(1, sizeof(*g));
        if (!g || !m3g_open(g)) goto fail;
    }
    if (!bind_gpu(g)) goto fail;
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

void *android_owner(nj_gles2 *);
int android_keep(nj_gles2 *, nj_surface *, nj_u4 *);
int android_covers(nj_gles2 *, int, int, int, int);
int android_restart_canvas(nj_gles2 *);
int android_fill(nj_gles2 *, const nj_gfx *, int, int, int, int);
int android_sprite(nj_gles2 *, const nj_gfx *, const nj_gfx_blit *);
unsigned android_compose(nj_gles2 *, nj_surface *, int *);
unsigned android_screen_serial(nj_gles2 *);
int android_read_screen(nj_gles2 *);

static void detach_gpu(M3gGpu *g) {
    if (g && m3g_current(g)) eglMakeCurrent(g->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

int android_panel(nj_gles2 *, nj_surface *);

static void flush_panel(M3gGpu *g) {
    if (!g->panel_active) return;
    g->panel_active = 0;
    if (!android_panel(g->backend, &g->panel)) g->failed = 1;
}

void android_observe(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (!rt->gpu_canvas) return;
    M3gGpu *g = rt->gpu;
    nj_u4 count;
    if (!bind_gpu(g)) {
        g->failed = 1;
    } else if (g->promoted) {
        // One readback suffices while both surfaces still share this image.
        nj_gles2_triangles_abort(g->backend);
        if (!android_read_screen(g->backend)) g->failed = 1;
        else for (int y = 0; y < vm->screen.height; ++y)
            memcpy((nj_u1 *)g->canvas.pixels + (size_t)y * g->canvas.stride,
                   (const nj_u1 *)vm->screen.pixels + (size_t)y * vm->screen.stride,
                   (size_t)vm->screen.width * 4);
    } else {
        flush_panel(g);
        if (nj_gles2_triangles_end(g->backend, &count) != NJ_GFX_ACCEL_DONE) g->failed = 1;
    }
    rt->gpu_canvas = NULL;
    if (!rt->rendering) detach_gpu(g);
}

void android_clear(nj_vm *vm, nj_surface *surf, int x, int y, int right, int bottom) {
    Runtime *rt = vm->port->ud;
    if (!rt->gpu_canvas) return;
    M3gGpu *g = rt->gpu;
    if (surf->pixels == g->canvas.pixels && android_covers(g->backend, x, y, right, bottom)) {
        g->panel_active = 0;
        nj_gles2_triangles_abort(g->backend);
        rt->gpu_canvas = NULL;
    } else
        android_observe(vm);
}

static int keep_canvas(void *ud, nj_u4 *submitted) {
    M3gGpu *g = android_owner(ud);
    if (android_keep(g->backend, &g->canvas, submitted)) {
        g->promoted = 0;
        g->mascot_canvas = 0;
        g->kept = g->changed = 1;
        return NJ_GFX_ACCEL_DONE;
    }
    return nj_gles2_triangles_end(g->backend, submitted);
}

static int sprite(void *ud, const nj_gfx *gfx, const nj_gfx_blit *b) {
    Runtime *rt = ud;
    M3gGpu *g = rt->gpu;
    if (g->promoted) {
        android_observe(rt->vm);
        return NJ_GFX_ACCEL_DECLINE;
    }
    if (g->panel_active) {
        if (b->rop != NJ_ROP_PAINT || b->xor_enabled || b->pixels == gfx->surf->pixels) {
            android_observe(rt->vm);
            return NJ_GFX_ACCEL_DECLINE;
        }
        nj_gfx layer = *gfx;
        layer.surf = &g->panel;
        nj_gfx_blit_software(&layer, b);
        return NJ_GFX_ACCEL_DONE;
    }
    int drawn = android_sprite(g->backend, gfx, b);
    if (drawn < 0) android_observe(rt->vm);
    g->changed = 1;
    return drawn > 0 ? NJ_GFX_ACCEL_DONE : NJ_GFX_ACCEL_DECLINE;
}

static int canvas_fill(void *ud, const nj_gfx *gfx, int x, int y, int w, int h) {
    Runtime *rt = ud;
    M3gGpu *g = rt->gpu;
    // A covering fill can start a new writable frame without copying
    // the previous LCD. Partial draws must preserve the old contents.
    if (g->promoted) {
        if (x || y || w != g->canvas.width || h != g->canvas.height ||
            gfx->use_xor || (gfx->color >> 24) != 255 || !android_restart_canvas(g->backend)) {
            android_observe(rt->vm);
            return NJ_GFX_ACCEL_DECLINE;
        }
        g->promoted = 0;
    }
    // A large opaque panel over a Mascot scene typically precedes many
    // border tiles and labels. Batch them without touching the guest image.
    if (!g->panel_active && rt->mascot.last_flush && !gfx->use_xor && (gfx->color >> 24) == 255 &&
        w >= g->canvas.width / 2 && h >= g->canvas.height / 2) {
        size_t bytes = (size_t)g->canvas.width * g->canvas.height * 4;
        if (!g->panel.pixels || g->panel.width != g->canvas.width || g->panel.height != g->canvas.height) {
            free(g->panel.pixels);
            g->panel = g->canvas;
            g->panel.stride = g->canvas.width * 4;
            g->panel.pixels = malloc(bytes);
        }
        if (g->panel.pixels) {
            memset(g->panel.pixels, 0, bytes);
            g->panel_active = g->panel_used = g->changed = 1;
        }
    }
    if (g->panel_active && !gfx->use_xor && (gfx->color >> 24) == 255) {
        nj_gfx layer;
        nj_gfx_init(&layer, &g->panel);
        layer.color = gfx->color;
        nj_gfx_fill_rect(&layer, x, y, w, h);
        return NJ_GFX_ACCEL_DONE;
    }
    flush_panel(g);
    int drawn = android_fill(rt->gpu->backend, gfx, x, y, w, h);
    if (drawn < 0) android_observe(rt->vm);
    rt->gpu->changed = 1;
    return drawn > 0 ? NJ_GFX_ACCEL_DONE : NJ_GFX_ACCEL_DECLINE;
}

// Keep the software fallback for dense menus without a batchable panel.
static int mascot_heavy_hud(Runtime *rt) {
    return rt->mascot.last_flush && (!rt->gpu || !rt->gpu->panel_used) &&
           rt->vm->gfx_calls - rt->mascot.last_flush > 8;
}

void android_accelerate(nj_vm *vm, nj_gfx *gfx) {
    static const nj_gfx_accel accel = {NJ_GFX_ACCEL_VERSION, canvas_fill, sprite};
    Runtime *rt = vm->port->ud;
    // Drawing after a swap must not overwrite the completed LCD.
    if (rt->rendering && (!rt->gpu->promoted || rt->gpu->mascot_canvas) && !mascot_heavy_hud(rt) &&
        gfx->surf->pixels == rt->gpu->canvas.pixels && bind_gpu(rt->gpu))
        nj_gfx_set_accel(gfx, &accel, rt);
    else
        android_observe(vm);
}

int android_glyphs(nj_gles2 *, nj_gfx *, const nj_u2 *, int, int, int, int);

void android_draw_text(nj_vm *vm, nj_gfx *gfx, const nj_u2 *text, int len, int x, int y, int anchor) {
    Runtime *rt = vm->port->ud;
    if (rt->gpu_canvas && rt->gpu->promoted) {
        android_observe(vm);
        nj_gfx_set_accel(gfx, NULL, NULL);
    }
    if (rt->gpu_canvas) {
        if (rt->gpu->panel_active && !gfx->use_xor && (gfx->color >> 24) == 255) {
            nj_gfx layer = *gfx;
            layer.surf = &rt->gpu->panel;
            nj_gfx_set_accel(&layer, NULL, NULL);
            nj_gfx_draw_text(&layer, text, len, x, y, anchor);
            return;
        }
        flush_panel(rt->gpu);
        int drawn = android_glyphs(rt->gpu->backend, gfx, text, len, x, y, anchor);
        rt->gpu->changed = 1;
        if (drawn > 0) return;
        if (drawn < 0) android_observe(vm);
        nj_gfx_set_accel(gfx, NULL, NULL);
    }
    nj_gfx_draw_text(gfx, text, len, x, y, anchor);
}

static void read_screen(M3gGpu *g) {
    if (!g->texture) return;
    if (!bind_gpu(g) || !android_read_screen(g->backend)) g->failed = 1;
    g->texture = 0;
}

void android_cpu_screen(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (!rt->gpu) return;
    if (rt->gpu->promoted) android_observe(vm);
    read_screen(rt->gpu);
    if (!rt->rendering) detach_gpu(rt->gpu);
}

int android_present(nj_vm *vm, int video) {
    Runtime *rt = vm->port->ud;
    M3gGpu *g = rt->gpu;
    if (!g) return 0;
    if (rt->rendering && rt->gpu_canvas && !video && rt->gpu_canvas == android_canvas(vm)) {
        if (!g->changed && g->texture) return 1;
        if (bind_gpu(g)) {
            flush_panel(g);
            unsigned texture = android_compose(g->backend, &vm->screen, &g->promoted);
            if (texture) {
                g->texture = texture;
                g->changed = 0;
                g->presented = 1;
                return 1;
            }
        }
    }
    android_observe(vm);
    read_screen(g);
    return 0;
}

int android_last_begin(void *ud, const nj_gfx_triangles_session *session);
int android_last_list(void *ud, const nj_gfx_triangles_list *list, nj_u4 *submitted);

void android_m3g_release(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    if (!rt->port.gfx_triangles_list) return;
    // Let the journal handle declines before taking ownership of the
    // completed colour attachment. Non-Canvas targets keep normal readback.
    rt->port.gfx_triangles_begin = android_last_begin;
    rt->port.gfx_triangles_list_trusted = android_last_list;
    nj_m3g_pump(vm);
    rt->port.gfx_triangles_begin = NULL;
    M3gGpu *g = rt->gpu;
    nj_ref buf = vm->paint_active && !g->cpu_only && nj_m3g_pending(vm) ? android_canvas(vm) : NULL;
    if (buf && nj_midp_surface(vm, buf, &g->canvas) && g->canvas.width == vm->screen.width &&
        g->canvas.height == vm->screen.height) {
        g->kept = 0;
        rt->port.gfx_triangles_end = keep_canvas;
        nj_m3g_flush_why(vm, NJ_M3G_FLUSH_PRESENT);
        rt->port.gfx_triangles_end = nj_gles2_triangles_end;
        if (g->kept) rt->gpu_canvas = buf;
    }
    rt->port.gfx_triangles_list_trusted = nj_gles2_triangles_list_trusted;
}

int android_mascot_bind(nj_gles2 *, nj_surface *, int);

nj_gles2 *android_mascot_context(nj_vm *vm, nj_surface *dst) {
    Runtime *rt = vm->port->ud;
    if (!rt->rendering || !vm->paint_active || rt->gpu_disabled ||
        dst->format != NJ_PIXFMT_ARGB8888 || dst->width != vm->screen.width ||
        dst->height != vm->screen.height) return NULL;
    nj_ref buf = android_canvas(vm);
    nj_surface canvas;
    if (!buf || !nj_midp_surface(vm, buf, &canvas) || canvas.pixels != dst->pixels) return NULL;
    if (!rt->port.gfx_triangles) android_m3g_begin(vm);
    M3gGpu *g = rt->gpu;
    if (!g || !rt->port.gfx_triangles || g->cpu_only || g->failed) return NULL;
    if (rt->gpu_canvas && (rt->gpu_canvas != buf || g->promoted)) android_observe(vm);
    g->canvas = canvas;
    return g->backend;
}

int android_mascot_target(nj_vm *vm) {
    Runtime *rt = vm->port->ud;
    M3gGpu *g = rt->gpu;
    flush_panel(g);
    if (!android_mascot_bind(g->backend, &g->canvas, !!rt->gpu_canvas)) return 0;
    g->mascot_canvas = 1;
    rt->gpu_canvas = android_canvas(vm);
    g->promoted = 0;
    g->changed = 1;
    return 1;
}

static void m3g_end(Runtime *rt) {
    if (rt->mascot.last_flush) {
        rt->mascot.heavy_hud = mascot_heavy_hud(rt);
        rt->mascot.last_flush = 0;
        if (rt->gpu) rt->gpu->panel_used = 0;
    }
    nj_port *p = &rt->port;
    if (p->gfx_triangles) nj_m3g_flush_why(rt->vm, NJ_M3G_FLUSH_PRESENT);
    p->gfx_triangles = NULL;
    p->gfx_triangles_list = NULL;
    p->gfx_triangles_list_trusted = NULL;
    p->gfx_triangles_end = NULL;
    p->gfx_triangles_abort = NULL;
    detach_gpu(rt->gpu);
}
