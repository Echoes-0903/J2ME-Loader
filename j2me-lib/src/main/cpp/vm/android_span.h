#pragma once

#include <arm_neon.h>

// Flat RGBA REPLACE, nearest sampling, REPEAT on both axes, ARGB8888 output.
// Pair S and T so each lane retains the scalar interpolation and division order.
static nj_u4 android_repeat_span(const m3g_span *p) {
    const m3g_sw *sw = p->sw;
    const nj_u1 *tex = sw->tex;
    const int width = sw->tex_w;
    const float32x2_t size = {(float)width, (float)sw->tex_h};
    const float32x2_t step = {p->dxh, p->dxk};
    float32x2_t st = {p->ph, p->pk};
    float g = p->pg;
    double z = p->pz;
    nj_s4 *depth = p->z + p->o;
    nj_u1 *dst = p->drow;
    nj_u4 drawn = 0;

    for (int x = p->xl; x <= p->xr; ++x, ++depth, dst += 4,
         st = vadd_f32(st, step), g += p->dxg, z += p->dxz) {
        nj_s4 key = p->depth_constant ? p->constant_key : sw_depth_key(z, p->depth_clamp);
        if (key <= 0 || key < *depth) continue;

        float32x2_t uv = vdiv_f32(st, vdup_n_f32(g));
        uv = vsub_f32(uv, vrndm_f32(uv));
        // Match sw_near_texel when a tiny negative coordinate rounds to one.
        uv = vbsl_f32(vcge_f32(uv, vdup_n_f32(1)), vdup_n_f32(0.999f), uv);
        uint32x2_t xy = vcvt_u32_f32(vmul_f32(uv, size));
        const nj_u1 *tp = tex + ((nj_size)xy[1] * width + xy[0]) * 4;
        nj_u4 c = ((nj_u4)tp[3] << 24) | ((nj_u4)tp[0] << 16) | ((nj_u4)tp[1] << 8) | tp[2];
        *depth = key;
        if (tp[3] < 255) c = sw_blend(c, m3g_pixel_read(dst, NJ_PIXFMT_ARGB8888), 64, 1);
        memcpy(dst, &c, sizeof(c));
        drawn = 1;
    }
    return drawn;
}
