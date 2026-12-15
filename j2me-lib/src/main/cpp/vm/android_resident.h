#pragma once

static int android_stage_color(nj_gles2 *s, const nj_surface *surf, int x, int y, int w, int h) {
    nj_gfx_blit src = {.pixels = surf->pixels, .stride = surf->stride, .format = surf->format,
                       .sx = x, .sy = y, .width = w, .height = h, .rop = NJ_ROP_SET};
    return stage_blit(s->upload, &src);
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
    s->tri_session_surface = canvas;
    s->tri_session_depth = NULL;
    *submitted = s->tri_session_triangles;
    return 1;
}

int android_covers(nj_gles2 *s, int x, int y, int right, int bottom) {
    return x <= s->tri_session_x && y <= s->tri_session_y && right >= s->tri_session_x + s->tri_session_w &&
           bottom >= s->tri_session_y + s->tri_session_h;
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
    frame_neutral(s);
    texture(s, s->source);
    if (!texture_upload(s, &s->source_storage, w, h, GL_RGBA, s->upload)) return -1;
    s->gl.BindFramebuffer(GL_FRAMEBUFFER, s->framebuffer);
    s->gl.Viewport(0, 0, dst.w, dst.h);
    s->gl.Enable(GL_BLEND);
    s->gl.BlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    s->gl.BlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    frame_draw(s, &dst, x, y, w, h, s->source, w, h, 0, 0, w, h, 0);
    s->gl.Disable(GL_BLEND);
    if (!clean_errors(s)) return -1;
    return x >= 0 && y >= 0 && x + w <= dst.w && y + h <= dst.h;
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
    s->gl.Disable(GL_SCISSOR_TEST);
    if (!clean_errors(s)) return -1;
    return x >= 0 && y >= 0 && x + w <= s->tri_session_w && y + h <= s->tri_session_h;
}

unsigned android_readbacks(nj_gles2 *s) { return s->readbacks; }

// The screen is distinct from the writable Canvas. A later paint must not
// change the last complete LCD, including a snapshot taken between paints.
GLuint android_compose(nj_gles2 *s, nj_surface *screen) {
    struct frame_slot *f = frame_get(s, screen);
    if (!f) return 0;
    int x = s->tri_session_x, y = s->tri_session_y, w = s->tri_session_w, h = s->tri_session_h;
    int border = w != f->w || h != f->h;
    frame_neutral(s);
    if (border && (!reserve(&s->upload, &s->upload_size, (size_t)f->w * f->h * 4) ||
                   !android_stage_color(s, s->tri_session_surface, 0, 0, f->w, f->h)))
        return 0;
    texture(s, f->tex);
    if (!texture_upload(s, &f->storage, f->w, f->h, GL_RGBA, border ? s->upload : NULL) || !frame_bind(s, f))
        return 0;
    frame_draw(s, f, x, y, w, h, s->target, w, h, 0, 0, w, h, 1);
    if (!clean_errors(s)) return 0;
    f->stale = 0;
    frame_dirties(f, 0, 0, f->w, f->h);
    return f->tex;
}

int android_read_screen(nj_gles2 *s) { return frame_commit(s, &s->frame[0]); }

// Use the VM's font metrics and coverage rasterizer. A white glyph on
// black yields the alpha mask for a single coloured overlay.
int android_glyphs(nj_gles2 *s, nj_gfx *g, const nj_u2 *text, int len, int x, int y, int anchor) {
    int w = g->clip_w, h = g->clip_h, left = g->clip_x, top = g->clip_y;
    if (w <= 0 || h <= 0) return 1;
    if (g->use_xor || (g->color >> 24) != 255 || !target_ok(g, left, top, w, h) || left < s->tri_session_x ||
        top < s->tri_session_y || left + w > s->tri_session_x + s->tri_session_w ||
        top + h > s->tri_session_y + s->tri_session_h)
        return 0;
    size_t bytes = (size_t)w * h * 4;
    if (!reserve(&s->depth_readback, &s->depth_readback_size, bytes)) return 0;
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
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            nj_u4 *pixel = mask + (size_t)j * w + i;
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
    return android_sprite(s, &glyph, &b) > 0;
}
