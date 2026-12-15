#pragma once

#include <arm_neon.h>

// Flat RGBA REPLACE, nearest sampling, REPEAT on both axes, ARGB8888 output.
static inline nj_u4 android_read_texel(const nj_u1 *tp) {
    // RGBA bytes to native ARGB in one unaligned load, REV and ROR.
    nj_u4 c;
    memcpy(&c, tp, sizeof(c));
    c = __builtin_bswap32(c);
    return (c >> 8) | (c << 24);
}

static inline void android_store_texel(nj_u4 c, int blend, int awrite,
                                       nj_s4 key, nj_s4 *depth, nj_u1 *dst) {
    *depth = key;
    if (blend == 64 && (c >> 24) != 255) {
        if (!(c >> 24)) return; // source-over still commits depth
        c = sw_blend(c, m3g_pixel_read(dst, NJ_PIXFMT_ARGB8888), 64, 1);
    } else if (!awrite)
        c = (c & 0x00ffffffu) | ((nj_u4)dst[3] << 24);
    memcpy(dst, &c, sizeof(c));
}

static inline __attribute__((always_inline))
nj_u4 android_repeat_pixels(const m3g_span *restrict p, int source_over) {
    const m3g_sw *sw = p->sw;
    const nj_u1 *tex = sw->tex;
    const int width = sw->tex_w, blend = source_over ? 64 : sw->blend, awrite = source_over || sw->awrite;
    const float32x2_t size = {(float)width, (float)sw->tex_h};
    // Advance both texture numerators and the duplicated perspective
    // denominator with one vector add per pixel, in scanline order.
    const float32x4_t step = {p->dxh, p->dxk, p->dxg, p->dxg};
    float32x4_t stg = {p->ph, p->pk, p->pg, p->pg};
    const uint32x4_t strides = {1, (unsigned)width, 1, (unsigned)width};
    const int direct = source_over || (!p->depth_clamp && !p->depth_constant);
    double z = p->pz;
    nj_s4 *depth = p->z + p->o;
    const int count = p->xr - p->xl + 1;
    nj_u4 drawn = 0;
    // For the usual small textures 0.999 and the largest float below
    // one select the same last texel. Never clamp ordinary UVs below 1.
    const int small = source_over || (width <= 512 && sw->tex_h <= 512);

    // Lanes are S0,T0,S1,T1. Advance twice in the original order to keep
    // the scalar rounding at texture seams, including after rejected pixels.
    for (int i = 0; i < count; i += 2) {
        float32x4_t next = vaddq_f32(stg, step);
        float32x4_t coords = vcombine_f32(vget_low_f32(stg), vget_low_f32(next));
        float32x4_t divisor = vcombine_f32(vget_high_f32(stg), vget_high_f32(next));
        const double z1 = z + p->dxz;
        nj_s4 k0, k1 = 0;
        if (direct && i + 1 < count) {
            k0 = (nj_s4)z;
            k1 = (nj_s4)z1;
        } else {
            k0 = p->depth_constant ? p->constant_key : sw_depth_key(z, p->depth_clamp);
            if (i + 1 < count)
                k1 = p->depth_constant ? p->constant_key : sw_depth_key(z1, p->depth_clamp);
        }
        z = z1 + p->dxz;
        stg = vaddq_f32(next, step);

        int a = k0 > 0 && k0 >= depth[i];
        int b = k1 > 0 && k1 >= depth[i + 1];
        if (!(a | b)) continue;

        float32x4_t uv = vdivq_f32(coords, divisor);
        uv = vsubq_f32(uv, vrndmq_f32(uv));
        if (small)
            uv = vminq_f32(uv, vdupq_n_f32(0x1.fffffep-1f));
        else
            uv = vbslq_f32(vcgeq_f32(uv, vdupq_n_f32(1)), vdupq_n_f32(0.999f), uv);
        uint32x4_t xy = vcvtq_u32_f32(vmulq_f32(uv, vcombine_f32(size, size)));
        // Form both texel offsets before moving them to the address registers.
        uint32x4_t terms = vmulq_u32(xy, strides);
        uint32x2_t offsets = vpadd_u32(vget_low_u32(terms), vget_high_u32(terms));
        nj_u1 *dst = p->drow + (nj_size)i * 4;
        // A pair usually survives the depth test together. Load both texels
        // before deciding if either needs source-over blending.
        nj_u4 c0 = a ? android_read_texel(tex + (nj_size)offsets[0] * 4) : 0;
        nj_u4 c1 = b ? android_read_texel(tex + (nj_size)offsets[1] * 4) : 0;
        if (a && b && awrite && (blend == 68 || (c0 & c1) >= 0xff000000u)) {
            memcpy(dst, &c0, 4);
            memcpy(dst + 4, &c1, 4);
            depth[i] = k0;
            depth[i + 1] = k1;
        } else {
            if (a) android_store_texel(c0, blend, awrite, k0, depth + i, dst);
            if (b) android_store_texel(c1, blend, awrite, k1, depth + i + 1, dst + 4);
        }
        drawn = 1;
    }
    return drawn;
}

static nj_u4 android_repeat_span(const m3g_span *p) {
    // Specialize the common source-over case once per row. The caller
    // already requires alpha writes for this blend mode.
    if (p->sw->blend == 64 && !p->depth_clamp && !p->depth_constant &&
        p->sw->tex_w <= 512 && p->sw->tex_h <= 512)
        return android_repeat_pixels(p, 1);
    return android_repeat_pixels(p, 0);
}
