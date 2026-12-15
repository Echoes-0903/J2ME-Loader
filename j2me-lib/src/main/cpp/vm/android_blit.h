#pragma once

#include <arm_neon.h>

// Eight byte channels. The biased high byte is exactly (sum + 127) / 255.
static inline uint8x8_t android_over(uint8x8_t src, uint8x8_t dst, uint8x8_t a) {
    uint16x8_t sum = vmlal_u8(vmull_u8(src, a), dst, vmvn_u8(a));
    sum = vaddq_u16(sum, vdupq_n_u16(128));
    return vaddhn_u16(sum, vshrq_n_u16(sum, 8));
}

// Four ARGB8888 sprite pixels, including mirrored rows. Caller excludes aliasing.
static inline void android_sprite_row(nj_u1 *dst, const nj_u1 *src, nj_s8 off, int n, int step) {
    const uint8x16_t indices = {3,3,3,3, 7,7,7,7, 11,11,11,11, 15,15,15,15};
    for (; n >= 4; n -= 4, off += 4 * step, dst += 16) {
        uint8x16_t pixels = vld1q_u8(src + (step < 0 ? off - 12 : off));
        uint32x4_t words = vreinterpretq_u32_u8(pixels);
        if (vmaxvq_u32(words) < 0x01000000u) continue;
        if (step < 0) {
            words = vrev64q_u32(words);
            pixels = vreinterpretq_u8_u32(vextq_u32(words, words, 2));
        }
        if (vminvq_u32(words) < 0xff000000u) {
            uint8x16_t a = vqtbl1q_u8(pixels, indices);
            uint8x16_t d = vld1q_u8(dst);
            pixels = vorrq_u8(pixels, vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u)));
            pixels = vcombine_u8(android_over(vget_low_u8(pixels), vget_low_u8(d), vget_low_u8(a)),
                                 android_over(vget_high_u8(pixels), vget_high_u8(d), vget_high_u8(a)));
        }
        vst1q_u8(dst, pixels);
    }
    for (; n; --n, off += step, dst += 4)
        nj_paint_argb_pixel(dst, nj_word_get(src + off, 0));
}
