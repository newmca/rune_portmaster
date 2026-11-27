/* ddraw.dll pixel formats: DDPIXELFORMAT <-> internal format ids and pixel
 * conversion to and from R,G,B,A bytes (used for render target readback,
 * write-back, colour fills and textures without a direct GLES2 format). */
#include "ddraw_private.h"

#include <string.h>

static const struct {
    DWORD flags, bits, r, g, b, a;
} pf_table[DDFMT_COUNT] = {
    [DDFMT_ARGB8888] = { DDPF_RGB | DDPF_ALPHAPIXELS, 32, 0xff0000, 0xff00, 0xff, 0xff000000 },
    [DDFMT_XRGB8888] = { DDPF_RGB, 32, 0xff0000, 0xff00, 0xff, 0 },
    [DDFMT_RGB888] = { DDPF_RGB, 24, 0xff0000, 0xff00, 0xff, 0 },
    [DDFMT_RGB565] = { DDPF_RGB, 16, 0xf800, 0x7e0, 0x1f, 0 },
    [DDFMT_ARGB1555] = { DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0x7c00, 0x3e0, 0x1f, 0x8000 },
    [DDFMT_XRGB1555] = { DDPF_RGB, 16, 0x7c00, 0x3e0, 0x1f, 0 },
    [DDFMT_ARGB4444] = { DDPF_RGB | DDPF_ALPHAPIXELS, 16, 0xf00, 0xf0, 0xf, 0xf000 },
};

enum dd_fmt dd_fmt_from_pf(const DDPIXELFORMAT *pf)
{
    if (pf->dwFlags & DDPF_ZBUFFER) {
        if (pf->dwZBufferBitDepth == 16)
            return DDFMT_D16;
        if (pf->dwZBufferBitDepth == 24 || pf->dwZBufferBitDepth == 32)
            return DDFMT_D24;
        return DDFMT_UNKNOWN;
    }
    if (!(pf->dwFlags & DDPF_RGB) || (pf->dwFlags & (DDPF_FOURCC | DDPF_PALETTEINDEXED8)))
        return DDFMT_UNKNOWN;
    DWORD a = (pf->dwFlags & DDPF_ALPHAPIXELS) ? pf->dwRGBAlphaBitMask : 0;
    for (int f = 1; f < DDFMT_COUNT; f++) {
        if (!pf_table[f].bits)
            continue;
        if (pf_table[f].bits == pf->dwRGBBitCount && pf_table[f].r == pf->dwRBitMask &&
            pf_table[f].g == pf->dwGBitMask && pf_table[f].b == pf->dwBBitMask && pf_table[f].a == a)
            return (enum dd_fmt)f;
    }
    return DDFMT_UNKNOWN;
}

void dd_pf_from_fmt(enum dd_fmt fmt, DDPIXELFORMAT *pf)
{
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    if (fmt == DDFMT_D16 || fmt == DDFMT_D24) {
        pf->dwFlags = DDPF_ZBUFFER;
        pf->dwZBufferBitDepth = fmt == DDFMT_D16 ? 16 : 24;
        pf->dwZBitMask = fmt == DDFMT_D16 ? 0xffff : 0xffffff;
        return;
    }
    if (fmt <= DDFMT_UNKNOWN || fmt >= DDFMT_COUNT || !pf_table[fmt].bits)
        return;
    pf->dwFlags = pf_table[fmt].flags;
    pf->dwRGBBitCount = pf_table[fmt].bits;
    pf->dwRBitMask = pf_table[fmt].r;
    pf->dwGBitMask = pf_table[fmt].g;
    pf->dwBBitMask = pf_table[fmt].b;
    pf->dwRGBAlphaBitMask = pf_table[fmt].a;
}

int dd_fmt_bytes(enum dd_fmt fmt)
{
    switch (fmt) {
    case DDFMT_ARGB8888: case DDFMT_XRGB8888: return 4;
    case DDFMT_RGB888: return 3;
    case DDFMT_RGB565: case DDFMT_ARGB1555: case DDFMT_XRGB1555: case DDFMT_ARGB4444: case DDFMT_D16:
        return 2;
    case DDFMT_D24: return 4;
    default: return 0;
    }
}

int dd_fmt_is_depth(enum dd_fmt fmt)
{
    return fmt == DDFMT_D16 || fmt == DDFMT_D24;
}

/* n-bit channel to 8 bits, replicating the high bits */
static inline uint8_t x5(unsigned v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t x6(unsigned v) { return (uint8_t)((v << 2) | (v >> 4)); }
static inline uint8_t x4(unsigned v) { return (uint8_t)(v * 17); }

void dd_fmt_to_rgba(enum dd_fmt fmt, const void *src, uint8_t *d, int n)
{
    const uint8_t *s8 = src;
    const uint16_t *s16 = src;
    for (int i = 0; i < n; i++, d += 4) {
        switch (fmt) {
        case DDFMT_ARGB8888:
            d[0] = s8[4 * i + 2]; d[1] = s8[4 * i + 1]; d[2] = s8[4 * i]; d[3] = s8[4 * i + 3];
            break;
        case DDFMT_XRGB8888:
            d[0] = s8[4 * i + 2]; d[1] = s8[4 * i + 1]; d[2] = s8[4 * i]; d[3] = 255;
            break;
        case DDFMT_RGB888:
            d[0] = s8[3 * i + 2]; d[1] = s8[3 * i + 1]; d[2] = s8[3 * i]; d[3] = 255;
            break;
        case DDFMT_RGB565: {
            unsigned v = s16[i];
            d[0] = x5(v >> 11); d[1] = x6((v >> 5) & 63); d[2] = x5(v & 31); d[3] = 255;
            break;
        }
        case DDFMT_ARGB1555: case DDFMT_XRGB1555: {
            unsigned v = s16[i];
            d[0] = x5((v >> 10) & 31); d[1] = x5((v >> 5) & 31); d[2] = x5(v & 31);
            d[3] = fmt == DDFMT_XRGB1555 || (v & 0x8000) ? 255 : 0;
            break;
        }
        case DDFMT_ARGB4444: {
            unsigned v = s16[i];
            d[0] = x4((v >> 8) & 15); d[1] = x4((v >> 4) & 15); d[2] = x4(v & 15); d[3] = x4(v >> 12);
            break;
        }
        default:
            d[0] = d[1] = d[2] = 0; d[3] = 255;
            break;
        }
    }
}

void dd_fmt_from_rgba(enum dd_fmt fmt, const uint8_t *s, void *dst, int n)
{
    uint8_t *d8 = dst;
    uint16_t *d16 = dst;
    for (int i = 0; i < n; i++, s += 4) {
        switch (fmt) {
        case DDFMT_ARGB8888: case DDFMT_XRGB8888:
            d8[4 * i] = s[2]; d8[4 * i + 1] = s[1]; d8[4 * i + 2] = s[0];
            d8[4 * i + 3] = fmt == DDFMT_ARGB8888 ? s[3] : 255;
            break;
        case DDFMT_RGB888:
            d8[3 * i] = s[2]; d8[3 * i + 1] = s[1]; d8[3 * i + 2] = s[0];
            break;
        case DDFMT_RGB565:
            d16[i] = (uint16_t)(((s[0] >> 3) << 11) | ((s[1] >> 2) << 5) | (s[2] >> 3));
            break;
        case DDFMT_ARGB1555: case DDFMT_XRGB1555:
            d16[i] = (uint16_t)(((fmt == DDFMT_XRGB1555 || s[3] >= 128) ? 0x8000 : 0) |
                                ((s[0] >> 3) << 10) | ((s[1] >> 3) << 5) | (s[2] >> 3));
            break;
        case DDFMT_ARGB4444:
            d16[i] = (uint16_t)(((s[3] >> 4) << 12) | ((s[0] >> 4) << 8) | ((s[1] >> 4) << 4) | (s[2] >> 4));
            break;
        default:
            break;
        }
    }
}

uint32_t dd_fmt_pack_color(enum dd_fmt fmt, D3DCOLOR c)
{
    uint8_t rgba[4] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, (uint8_t)(c >> 24) };
    uint32_t out = 0;
    if (fmt == DDFMT_ARGB8888 || fmt == DDFMT_XRGB8888 || fmt == DDFMT_RGB888)
        return c;
    dd_fmt_from_rgba(fmt, rgba, &out, 1);
    return out;
}
