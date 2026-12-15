#pragma once

#include <arm_neon.h>

// Flat RGBA REPLACE, nearest sampling, REPEAT on both axes, ARGB8888 output.
static inline void android_store_texel(const nj_u1 *tex, int width, int blend, int awrite,
                                       uint32x2_t xy,
                                       nj_s4 key, nj_s4 *depth, nj_u1 *dst) {
    const nj_u1 *tp = tex + ((nj_size)xy[1] * width + xy[0]) * 4;
    nj_u4 c = ((nj_u4)tp[3] << 24) | ((nj_u4)tp[0] << 16) | ((nj_u4)tp[1] << 8) | tp[2];
    *depth = key;
    if (blend == 64 && tp[3] < 255)
        c = sw_blend(c, m3g_pixel_read(dst, NJ_PIXFMT_ARGB8888), 64, 1);
    else if (!awrite)
        c = (c & 0x00ffffffu) | ((nj_u4)dst[3] << 24);
    memcpy(dst, &c, sizeof(c));
}

static nj_u4 android_repeat_span(const m3g_span *restrict p) {
    const m3g_sw *sw = p->sw;
    const nj_u1 *tex = sw->tex;
    const int width = sw->tex_w, blend = sw->blend, awrite = sw->awrite;
    const float32x2_t size = {(float)width, (float)sw->tex_h};
    const float32x2_t step = {p->dxh, p->dxk};
    float32x2_t st = {p->ph, p->pk};
    float g = p->pg;
    double z = p->pz;
    nj_s4 *depth = p->z + p->o;
    const int count = p->xr - p->xl + 1;
    nj_u4 drawn = 0;

    // Lanes are S0,T0,S1,T1. Advance twice in the original order to keep
    // the scalar rounding at texture seams, including after rejected pixels.
    for (int i = 0; i < count; i += 2) {
        float32x2_t next = vadd_f32(st, step);
        float32x4_t coords = vcombine_f32(st, next);
        float g1 = g + p->dxg;
        float32x4_t divisor = vcombine_f32(vdup_n_f32(g), vdup_n_f32(g1));
        nj_s4 k0 = p->depth_constant ? p->constant_key : sw_depth_key(z, p->depth_clamp);
        z += p->dxz;
        nj_s4 k1 = 0;
        if (i + 1 < count)
            k1 = p->depth_constant ? p->constant_key : sw_depth_key(z, p->depth_clamp);
        z += p->dxz;
        st = vadd_f32(next, step);
        g = g1 + p->dxg;

        int a = k0 > 0 && k0 >= depth[i];
        int b = k1 > 0 && k1 >= depth[i + 1];
        if (!(a | b)) continue;

        float32x4_t uv = vdivq_f32(coords, divisor);
        uv = vsubq_f32(uv, vrndmq_f32(uv));
        uv = vbslq_f32(vcgeq_f32(uv, vdupq_n_f32(1)), vdupq_n_f32(0.999f), uv);
        uint32x4_t xy = vcvtq_u32_f32(vmulq_f32(uv, vcombine_f32(size, size)));
        nj_u1 *dst = p->drow + (nj_size)i * 4;
        if (a) android_store_texel(tex, width, blend, awrite, vget_low_u32(xy), k0, depth + i, dst);
        if (b) android_store_texel(tex, width, blend, awrite, vget_high_u32(xy), k1, depth + i + 1, dst + 4);
        drawn = 1;
    }
    return drawn;
}
