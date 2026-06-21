#include <string.h>
#include "protocol.h"

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

usbmon_pkt_t usbmon_encode(usbmon_cmd_t cmd,
                            uint16_t x, uint16_t y,
                            uint16_t ex, uint16_t ey)
{
    usbmon_pkt_t p;
    p.b[0] = (uint8_t)(x >> 2);
    p.b[1] = (uint8_t)(((x & 3) << 6) | (y >> 4));
    p.b[2] = (uint8_t)(((y & 15) << 4) | (ex >> 6));
    p.b[3] = (uint8_t)(((ex & 63) << 2) | (ey >> 8));
    p.b[4] = (uint8_t)(ey & 0xFF);
    p.b[5] = (uint8_t)cmd;
    return p;
}

void usbmon_identify(usbmon_info_t *info, const uint8_t resp[6])
{
    static const uint8_t r1[6] = {1,1,1,1,1,1};
    static const uint8_t r2[6] = {2,2,2,2,2,2};
    static const uint8_t r3[6] = {3,3,3,3,3,3};

    info->orientation = ORIENT_PORTRAIT;
    if (memcmp(resp, r1, 6) == 0) {
        info->native_w = 320; info->native_h = 480;
        info->model    = "UsbPCMonitor 3.5\"";
    } else if (memcmp(resp, r2, 6) == 0) {
        info->native_w = 480; info->native_h = 800;
        info->model    = "UsbPCMonitor 5\"";
    } else if (memcmp(resp, r3, 6) == 0) {
        info->native_w = 600; info->native_h = 1024;
        info->model    = "UsbPCMonitor 7\"";
    } else {
        info->native_w = 320; info->native_h = 480;
        info->model    = "Turing Smart Screen 3.5\"";
    }
}

void usbmon_effective_size(const usbmon_info_t *info,
                            uint16_t *w, uint16_t *h)
{
    if (info->orientation == ORIENT_LANDSCAPE ||
        info->orientation == ORIENT_REVERSE_LANDSCAPE) {
        *w = info->native_h;
        *h = info->native_w;
    } else {
        *w = info->native_w;
        *h = info->native_h;
    }
}

/* --------------------------------------------------------------------------
 * RGB888 → RGB565 little-endian
 * -------------------------------------------------------------------------- */

#ifdef __ARM_NEON
static void rgb888_to_rgb565_neon(const uint8_t * restrict src,
                                   uint16_t * restrict dst, size_t npix)
{
    size_t i = 0;
    for (; i + 8 <= npix; i += 8) {
        uint8x8x3_t px = vld3_u8(src + i * 3);

        /* Widen channels to 16-bit, extract significant bits */
        uint16x8_t r = vshlq_n_u16(vmovl_u8(vshr_n_u8(px.val[0], 3)), 11);
        uint16x8_t g = vshlq_n_u16(vmovl_u8(vshr_n_u8(px.val[1], 2)),  5);
        uint16x8_t b = vmovl_u8(vshr_n_u8(px.val[2], 3));

        vst1q_u16(dst + i, vorrq_u16(vorrq_u16(r, g), b));
    }
    /* Scalar tail */
    for (; i < npix; i++) {
        uint16_t r = ((uint16_t)src[i*3+0] >> 3) & 0x1F;
        uint16_t g = ((uint16_t)src[i*3+1] >> 2) & 0x3F;
        uint16_t b = ((uint16_t)src[i*3+2] >> 3) & 0x1F;
        dst[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
}
#endif /* __ARM_NEON */

void rgb888_to_rgb565_le(const uint8_t *src, uint16_t *dst, size_t npix)
{
#ifdef __ARM_NEON
    rgb888_to_rgb565_neon(src, dst, npix);
#else
    for (size_t i = 0; i < npix; i++) {
        uint16_t r = ((uint16_t)src[i*3+0] >> 3) & 0x1F;
        uint16_t g = ((uint16_t)src[i*3+1] >> 2) & 0x3F;
        uint16_t b = ((uint16_t)src[i*3+2] >> 3) & 0x1F;
        uint16_t v = (uint16_t)((r << 11) | (g << 5) | b);
        /* Emit as little-endian regardless of host endianness */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        v = __builtin_bswap16(v);
#endif
        dst[i] = v;
    }
#endif
}
