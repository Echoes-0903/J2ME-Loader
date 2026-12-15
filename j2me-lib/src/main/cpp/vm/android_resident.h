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
