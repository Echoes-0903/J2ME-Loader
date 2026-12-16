#pragma once

#include <android/log.h>
#include <GLES3/gl3.h>

// ARGB is stored as BGRA bytes on Android. The upload buffer never
// aliases the Canvas. Keep each row independent of its source stride.
static void android_stage_color(nj_gles2 *s, const nj_surface *surf, int x, int y, int w, int h) {
    nj_u1 *restrict dst = s->upload;
    for (int j = 0; j < h; ++j) {
        const nj_u1 *src = (const nj_u1 *)surf->pixels + (size_t)(y+j)*surf->stride + x*4;
        for (int i = 0; i < w; ++i) {
            dst[4*i] = src[4*i+2];
            dst[4*i+1] = src[4*i+1];
            dst[4*i+2] = src[4*i];
            dst[4*i+3] = src[4*i+3];
        }
        dst += w*4;
    }
}

// A zero key seeds the far plane. Avoid a texture upload and depth shader
// when the entire region is clear, retaining the normal seed for mixed draws.
static int android_depth_clear(const nj_s4 *depth, int stride, int x, int y, int w, int h) {
    if (!depth) return 1;
    for (int i = 0; i < h; ++i) {
        const nj_s4 *row = depth + (size_t)(y+i)*stride + x;
        nj_u4 bits = 0;
        for (int j = 0; j < w; ++j) bits |= row[j];
        if (bits) return 0;
    }
    return 1;
}

// A uniform seed can be cleared on the GPU instead of uploading a screenful
// of identical pixels. Check the actual surface: a game may have drawn since clear().
static int android_solid_clear(nj_gles2 *s, const nj_surface *surf, int x, int y, int w, int h,
                               const nj_s4 *depth, int stride) {
    const nj_u1 *base = (const nj_u1 *)surf->pixels + (size_t)y * surf->stride + x * 4;
    nj_u4 color;
    memcpy(&color, base, 4);
    for (int j = 0; j < h; ++j) {
        const nj_u1 *row = base + (size_t)j * surf->stride;
        nj_u4 different = 0;
        for (int i = 0; i < w; ++i) {
            nj_u4 c;
            memcpy(&c, row + i * 4, 4);
            different |= c ^ color;
        }
        if (different) return 0;
    }
    if (!android_depth_clear(depth, stride, x, y, w, h)) return 0;
    s->gl.DepthMask(GL_TRUE);
    s->gl.ClearDepthf(1.f);
    s->gl.ClearColor(((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f,
                     (color & 255) / 255.f, (color >> 24) / 255.f);
    s->gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    s->opaque = (color >> 24) == 255;
    s->clears++;
    return 1;
}

// A release session contains one final list. Both paths upload the whole
// vertex array before their first draw. triangle_arrays(s,0) unbinds it.
static int android_vertices(nj_gles2 *s, nj_u4 count) {
    triangle_state *t = s->geometry;
    if (!t->vertex_buffer) s->gl.GenBuffers(1, &t->vertex_buffer);
    if (!t->vertex_buffer) return 0;
    s->gl.BindBuffer(GL_ARRAY_BUFFER, t->vertex_buffer);
    s->gl.BufferData(GL_ARRAY_BUFFER, (size_t)count * 3 * sizeof(*t->vertices),
                     t->vertices, GL_STREAM_DRAW);
    if (!clean_errors(s)) {
        s->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
        return 0;
    }
    static const GLint sizes[] = {2, 1, 3, 4};
    static const size_t offsets[] = {
        offsetof(triangle_vertex_gpu, position), offsetof(triangle_vertex_gpu, depth),
        offsetof(triangle_vertex_gpu, uvq), offsetof(triangle_vertex_gpu, color)
    };
    for (GLuint i = 0; i < 4; ++i) {
        s->gl.EnableVertexAttribArray(i);
        s->gl.VertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, sizeof(*t->vertices),
                                  (const void *)offsets[i]);
    }
    return 1;
}

void *android_owner(nj_gles2 *s) { return s->config.ud; }

// releaseTarget leaves a colour-only session. The VM roots the Canvas image
// until the next covering clear or CPU observation. Never keep the journal's
// scratch surface or the guest depth array beyond the callback.
int android_keep(nj_gles2 *s, nj_surface *canvas, nj_u4 *submitted) {
    if (!s->tri_session || s->tri_session_write || !s->tri_session_have ||
        s->tri_session_surface->pixels != canvas->pixels ||
        s->tri_session_surface->format != NJ_PIXFMT_ARGB8888 ||
        s->tri_session_surface->stride != canvas->stride)
        return 0;
    // Later overlays can extend beyond the packet union. The entire viewport
    // was seeded, so it is safe to commit it on a subsequent CPU observation.
    s->tri_session_cx0 = s->tri_session_x;
    s->tri_session_cy0 = s->tri_session_y;
    s->tri_session_cx1 = s->tri_session_x + s->tri_session_w;
    s->tri_session_cy1 = s->tri_session_y + s->tri_session_h;
    s->tri_session_surface = canvas;
    s->tri_session_depth = NULL;
    *submitted = s->tri_session_triangles;
    return 1;
}

// The same full-size colour attachment can receive consecutive Mascot flushes.
int android_mascot_bind(nj_gles2 *s, nj_surface *canvas, int reuse) {
    if (!reuse) {
        nj_gfx_triangles_session session = {.version = NJ_GFX_TRIANGLES_SESSION_VERSION,
            .surface = canvas, .width = canvas->width, .height = canvas->height};
        s->discard_depth = 1;
        int result = nj_gles2_triangles_begin(s, &session);
        s->discard_depth = 0;
        if (result != NJ_GFX_ACCEL_DONE) return 0;
        // Allocate storage on the first Mascot bind. The slot has no
        // cached contents until a panel has actually been uploaded.
        struct overlay_slot *panel = &s->overlays[ANDROID_OVERLAYS];
        if (!panel->texture) {
            s->gl.GenTextures(1, &panel->texture);
            if (panel->texture) {
                texture(s, panel->texture);
                texture_upload(s, &panel->storage, canvas->width, canvas->height, GL_RGBA, NULL);
            }
        }
        s->tri_session_have = 1;
        s->tri_session_cx1 = canvas->width;
        s->tri_session_cy1 = canvas->height;
    } else if (!s->tri_session || s->tri_session_w != canvas->width ||
               s->tri_session_h != canvas->height) return 0;
    // Mascot writes opaque fragments, preserving the opacity established
    // by the initial solid seed or a later full Canvas clear.
    frame_neutral(s);
    s->gl.BindFramebuffer(GL_FRAMEBUFFER, s->framebuffer);
    s->gl.Viewport(0, 0, canvas->width, canvas->height);
    return 1;
}

unsigned android_shader(nj_gles2 *s, unsigned type, const char *src) {
    return shader(s, type, src);
}

int android_covers(nj_gles2 *s, int x, int y, int right, int bottom) {
    return x <= s->tri_session_x && y <= s->tri_session_y && right >= s->tri_session_x + s->tri_session_w &&
           bottom >= s->tri_session_y + s->tri_session_h;
}

// Cache the actual clipped pixels, never a pointer into the guest heap.
// Mutable Images and the shared glyph scratch buffer can change between draws.
static GLuint android_overlay(nj_gles2 *s, int w, int h, nj_surface *panel) {
    // Panel slots retain Android BGRA bytes; sprite slots use staged RGBA.
    const void *pixels = panel ? panel->pixels : s->upload;
    size_t bytes = (size_t)w * h * 4;
    if (bytes <= 128 * 1024 || panel) {
        // Keep one full-size layer separate from the rotating sprite slots.
        unsigned first = panel ? ANDROID_OVERLAYS : 0;
        unsigned end = panel ? ANDROID_OVERLAYS + 1 : ANDROID_OVERLAYS;
        for (unsigned i = first; i < end; ++i) {
            struct overlay_slot *slot = &s->overlays[i];
            if (slot->rgba && slot->storage.width == w && slot->storage.height == h &&
                !memcmp(slot->rgba, pixels, bytes)) {
                ++s->sprite_hits;
                return slot->texture;
            }
        }
        struct overlay_slot *slot = &s->overlays[panel ? first : s->next_overlay++ % end];
        if (!slot->texture) s->gl.GenTextures(1, &slot->texture);
        if (slot->texture && (panel || reserve(&slot->rgba, &slot->capacity, bytes))) {
            texture(s, slot->texture);
            if (panel) {
                // The dedicated panel texture receives Android BGRA bytes.
                s->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
                s->gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED);
            }
            if (!texture_upload(s, &slot->storage, w, h, GL_RGBA, pixels)) return 0;
            if (panel) {
                // Keep the uploaded pixels for comparison. Reuse the previous
                // panel as scratch rather than copying the entire Canvas.
                void *scratch = slot->rgba;
                if (slot->capacity < bytes) {
                    free(scratch);
                    scratch = NULL;
                }
                slot->rgba = panel->pixels;
                slot->capacity = bytes;
                panel->pixels = scratch;
            } else {
                memcpy(slot->rgba, pixels, bytes);
            }
            ++s->sprite_uploads;
            return slot->texture;
        }
    }
    if (panel) {
        if (!reserve(&s->upload, &s->upload_size, bytes)) return 0;
        android_stage_color(s, panel, 0, 0, w, h);
    }
    texture(s, s->source);
    ++s->sprite_uploads;
    return texture_upload(s, &s->source_storage, w, h, GL_RGBA, s->upload) ? s->source : 0;
}

static int draw_overlay(nj_gles2 *s, int x, int y, int w, int h, nj_surface *panel) {
    struct frame_slot dst = {.w = s->tri_session_w, .h = s->tri_session_h};
    frame_neutral(s);
    GLuint overlay = android_overlay(s, w, h, panel);
    if (!overlay) return -1;
    s->gl.BindFramebuffer(GL_FRAMEBUFFER, s->framebuffer);
    s->gl.Viewport(0, 0, dst.w, dst.h);
    s->gl.Enable(GL_BLEND);
    s->gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    s->gl.BlendFuncSeparate(panel ? GL_ONE : GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    frame_draw(s, &dst, x, y, w, h, overlay, w, h, 0, 0, w, h, 0);
    s->gl.Disable(GL_BLEND);
    if (!clean_errors(s)) return -1;
    return x >= 0 && y >= 0 && x + w <= dst.w && y + h <= dst.h;
}

// LCDUI source-over on transparent black produces premultiplied pixels.
int android_panel(nj_gles2 *s, nj_surface *panel) {
    return draw_overlay(s, 0, 0, panel->width, panel->height, panel) > 0;
}

// Draw the intersection directly over the M3G colour attachment. When
// straddling its edge, let LCDUI update the CPU-owned border as well.
int android_sprite(nj_gles2 *s, const nj_gfx *g, const nj_gfx_blit *b) {
    int x = b->clip_x - s->tri_session_x, y = b->clip_y - s->tri_session_y;
    int w = b->clip_w, h = b->clip_h;
    struct frame_slot dst = {.w = s->tri_session_w, .h = s->tri_session_h};
    if (x >= dst.w || y >= dst.h || x + w <= 0 || y + h <= 0) return 0;
    if (b->transform || b->xor_enabled || b->mask || b->alpha != 255 || b->format != NJ_PIXFMT_ARGB8888 ||
        b->rop != NJ_ROP_PAINT || b->pixels == g->surf->pixels || !dimensions(s, w, h))
        return -1;
    nj_gfx_blit src = *b;
    src.sx += (int)((nj_s8)b->clip_x - b->dx - g->translate_x);
    src.sy += (int)((nj_s8)b->clip_y - b->dy - g->translate_y);
    src.width = w;
    src.height = h;
    src.rop = NJ_ROP_SET;
    if (!reserve(&s->upload, &s->upload_size, (size_t)w * h * 4) || !stage_blit(s->upload, &src)) return -1;
    return draw_overlay(s, x, y, w, h, NULL);
}

int android_restart_canvas(nj_gles2 *s) {
    return prepare(s, s->tri_session_w, s->tri_session_h);
}

int android_fill(nj_gles2 *s, const nj_gfx *g, int x, int y, int w, int h) {
    x -= s->tri_session_x;
    y -= s->tri_session_y;
    if (x >= s->tri_session_w || y >= s->tri_session_h || x + w <= 0 || y + h <= 0) return 0;
    nj_u4 c = g->color;
    if (g->use_xor || (c >> 24) != 255) return -1;
    frame_neutral(s);
    s->gl.BindFramebuffer(GL_FRAMEBUFFER, s->framebuffer);
    s->gl.Enable(GL_SCISSOR_TEST);
    s->gl.Scissor(x, y, w, h);
    s->gl.ClearColor(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, 1.f);
    s->gl.Clear(GL_COLOR_BUFFER_BIT);
    if (!x && !y && w == s->tri_session_w && h == s->tri_session_h) s->opaque = 1;
    s->gl.Disable(GL_SCISSOR_TEST);
    if (!clean_errors(s)) return -1;
    return x >= 0 && y >= 0 && x + w <= s->tri_session_w && y + h <= s->tri_session_h;
}

void android_log_frames(nj_gles2 *s, unsigned frames) {
    __android_log_print(ANDROID_LOG_INFO, "J2meVm",
                        "GL frames=%u readbacks=%u overlays=%u uploads=%u clears=%u border=%u swaps=%u copies=%u",
                        frames, s->readbacks, s->sprite_hits, s->sprite_uploads, s->clears, s->border_bytes,
                        s->swaps, s->copies);
}

// Only CPU-owned strips outside the 3D viewport may be uploaded here.
static int android_strip(nj_gles2 *s, int x, int y, int w, int h, int reuse) {
    if (!w || !h) return 1;
    nj_surface *canvas = s->tri_session_surface;
    size_t row = (size_t)w * 4, pitch = (size_t)canvas->width * 4;
    const nj_u1 *src = (const nj_u1 *)canvas->pixels + (size_t)y * canvas->stride + x * 4;
    nj_u1 *last = s->border + y * pitch + x * 4;
    int first = 0;
    if (reuse) {
        while (first < h && !memcmp(last + first * pitch, src + (size_t)first * canvas->stride, row))
            ++first;
        if (first == h) return 1;
        while (h > first + 1 && !memcmp(last + (h - 1) * pitch, src + (size_t)(h - 1) * canvas->stride, row))
            --h;
    }
    size_t bytes = row * (h - first);
    if (!reserve(&s->upload, &s->upload_size, bytes)) return 0;
    android_stage_color(s, canvas, x, y + first, w, h - first);
    s->gl.TexSubImage2D(GL_TEXTURE_2D, 0, x, y + first, w, h - first, GL_RGBA, GL_UNSIGNED_BYTE, s->upload);
    for (int i = first; i < h; ++i)
        memcpy(last + i * pitch, src + (size_t)i * canvas->stride, row);
    s->border_bytes += bytes;
    return 1;
}

// The screen is distinct from the writable Canvas. A later paint must not
// change the last complete LCD, including a snapshot taken between paints.
GLuint android_compose(nj_gles2 *s, nj_surface *screen, int *promoted) {
    struct frame_slot *f = frame_get(s, screen);
    if (!f) return 0;
    int x = s->tri_session_x, y = s->tri_session_y, w = s->tri_session_w, h = s->tri_session_h;
    int border = w != f->w || h != f->h;
    int reuse = s->border_w == w && s->border_h == h && s->border_x == x && s->border_y == y;
    s->border_w = 0;
    if (!border && !x && !y && s->opaque) {
        // Keep the session FBO attached for Canvas observation. prepare()
        // will attach the old LCD texture before the next writable session.
        GLuint next = f->tex;
        texture_storage storage = f->storage;
        f->tex = s->target;
        f->storage = s->target_storage;
        s->target = next;
        s->target_storage = storage;
        *promoted = 1;
        s->swaps++;
        f->stale = 0;
        frame_dirties(f, 0, 0, w, h);
        return f->tex;
    }
    frame_neutral(s);
    texture(s, f->tex);
    if (!texture_upload(s, &f->storage, f->w, f->h, GL_RGBA, NULL)) return 0;
    if (border && (!reserve(&s->border, &s->border_capacity, (size_t)f->w * f->h * 4) ||
                   !android_strip(s, 0, 0, f->w, y, reuse) ||
                   !android_strip(s, 0, y + h, f->w, f->h - y - h, reuse) ||
                   !android_strip(s, 0, y, x, h, reuse) ||
                   !android_strip(s, x + w, y, f->w - x - w, h, reuse))) return 0;
    if (!frame_bind(s, f)) return 0;
    frame_draw(s, f, x, y, w, h, s->target, w, h, 0, 0, w, h, 1);
    if (!clean_errors(s)) return 0;
    s->copies++;
    s->border_x = x;
    s->border_y = y;
    s->border_w = w;
    s->border_h = h;
    f->stale = 0;
    frame_dirties(f, 0, 0, f->w, f->h);
    return f->tex;
}

unsigned android_screen_serial(nj_gles2 *s) { return s->frame[0].storage.serial; }

int android_read_screen(nj_gles2 *s) { return frame_commit(s, &s->frame[0]); }

// Use the VM's font metrics and coverage rasterizer. A white glyph on
// black yields the alpha mask for a single coloured overlay.
void android_text_band(const nj_font *, const nj_u2 *, int, int, int, int *, int *);

int android_glyphs(nj_gles2 *s, nj_gfx *g, const nj_u2 *text, int len, int x, int y, int anchor) {
    int w = g->clip_w, h = g->clip_h, left = g->clip_x, top = g->clip_y;
    if (w <= 0 || h <= 0) return 1;
    if (g->use_xor || (g->color >> 24) != 255 || !target_ok(g, left, top, w, h)) return -1;
    android_text_band(g->font, text, len, (int)((nj_s8)y + g->translate_y), anchor, &top, &h);
    if (h <= 0) return 1;
    // A full-screen clip can still contain a small label over the viewport.
    // Let the actual glyph bounds decide which parts need GPU and CPU drawing.
    if (left >= s->tri_session_x + s->tri_session_w || top >= s->tri_session_y + s->tri_session_h ||
        left + w <= s->tri_session_x || top + h <= s->tri_session_y) return 0;
    size_t bytes = (size_t)w * h * 4;
    if (!reserve(&s->depth_readback, &s->depth_readback_size, bytes)) return -1;
    nj_u4 *mask = (nj_u4 *)s->depth_readback;
    memset(mask, 0, bytes);
    nj_surface surface = {
        .pixels = mask, .width = w, .height = h, .stride = w * 4, .bpp = 4, .format = NJ_PIXFMT_ARGB8888};
    nj_gfx glyph;
    nj_gfx_init(&glyph, &surface);
    glyph.font = g->font;
    glyph.color = 0xffffffffu;
    glyph.translate_x = (int)((nj_s8)g->translate_x - left);
    glyph.translate_y = (int)((nj_s8)g->translate_y - top);
    nj_gfx_draw_text(&glyph, text, len, x, y, anchor);
    int x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int j = 0; j < h; ++j) {
        // Most rows in a full-screen clip contain no glyph pixels.
        nj_u4 *row = mask + (size_t)j * w;
        nj_u4 bits = 0;
        for (int i = 0; i < w; ++i) bits |= row[i];
        if (!bits) continue;
        for (int i = 0; i < w; ++i) {
            nj_u4 *pixel = row + i;
            if (!(*pixel & 255)) {
                *pixel = 0;
                continue;
            }
            *pixel = (*pixel << 24) | (g->color & 0xffffffu);
            if (i < x0) x0 = i;
            if (j < y0) y0 = j;
            if (i >= x1) x1 = i + 1;
            if (j >= y1) y1 = j + 1;
        }
    }
    if (!x1) return 1;
    nj_gfx_blit b = {.pixels = (const nj_u1 *)mask,
                     .stride = w * 4,
                     .format = NJ_PIXFMT_ARGB8888,
                     .alpha = 255,
                     .rop = NJ_ROP_PAINT,
                     .sx = x0,
                     .sy = y0,
                     .width = x1 - x0,
                     .height = y1 - y0,
                     .clip_x = left + x0,
                     .clip_y = top + y0,
                     .clip_w = x1 - x0,
                     .clip_h = y1 - y0,
                     .dx = left + x0,
                     .dy = top + y0};
    glyph.translate_x = glyph.translate_y = 0;
    glyph.surf = g->surf;
    return android_sprite(s, &glyph, &b);
}
