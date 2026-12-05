/*
 * hwcomposer.n94 -- Slate OS, Android edition, iPad 2 (K93)
 *
 * A hardware composer with no hardware behind it: it puts Android's windows
 * onto the kernel's framebuffer with the CPU, without OpenGL.
 *
 * Why it exists (measured on the iPad, 2026-12-03): with no GPU driver,
 * SurfaceFlinger composed through SwiftShader, and one 1024x768 frame of the
 * home screen cost 9.5 s of CPU on the Cortex-A9 -- every process that waits
 * for a frame then misses Android's "not responding" deadlines.  Composition
 * is copies and "source over" blends of screen-aligned rectangles; NEON does
 * a full-screen blend in tens of milliseconds.
 *
 * What it does
 *  - prepare(): every layer it can draw becomes HWC_OVERLAY, so SurfaceFlinger
 *    draws nothing itself and never touches GL.  A layer it cannot draw (a
 *    format other than 32-bit RGB, a layer SurfaceFlinger marked "skip")
 *    stays HWC_FRAMEBUFFER together with everything between the lowest and
 *    the highest such layer; SurfaceFlinger renders those with GL into the
 *    framebuffer target, which is then blended in at their place.
 *  - set(): draws the layers bottom to top into a buffer in ordinary memory
 *    (blending reads the destination; the framebuffer is slow to read), then
 *    copies that to the framebuffer, swapping red and blue if the panel
 *    wants BGR.
 *  - only what changed: SurfaceFlinger says for each layer which part of its
 *    buffer is new (surfaceDamage, HWC 1.5; for windows drawn in software
 *    that is the rectangle the application locked -- frameworks/native patch
 *    0004).  If nothing about the layers' geometry changed since the last
 *    frame, only the bounding box of the changed parts is composed and
 *    copied out; the buffer still holds the rest.  A changed layer list, a
 *    layer SurfaceFlinger drew with GL, or coming back from a blank screen
 *    redraw everything.  debug.slate.hwc.full=1 always does.
 *  - video: a YV12 buffer (what Android's software decoders render into;
 *    gralloc.default allocates them since hardware/libhardware patch 0001)
 *    is converted to R G B and scaled to its place here, one source row at
 *    a time with NEON.  Nearest neighbour, BT.601 limited range whatever
 *    the stream says (HWC 1 does not pass the colour space).
 *  - vsync: a thread and a clock.  The rate is ro.slate.hwc.fps (default
 *    30): nothing here is tied to the panel's refresh, and at 30 the
 *    applications draw half as often.
 *
 * gralloc.default's buffer handle carries no width, stride or format;
 * SurfaceFlinger (frameworks/native patch 0002) writes them into
 * hwc_layer_1_t::reserved, and marks dim layers there.
 *
 * debug.slate.hwc=0 (before SurfaceFlinger starts): open() fails and
 * SurfaceFlinger falls back to the framebuffer HAL and GL, as before.
 * debug.slate.hwc.gles=1: keep the composer but leave every layer to GL.
 * `dumpsys SurfaceFlinger` shows the counters kept here.
 */

#define LOG_TAG "hwcomposer.n94"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <linux/fb.h>

#include <arm_neon.h>

#include <cutils/properties.h>
#include <hardware/hardware.h>
#include <hardware/hwcomposer.h>
#include <log/log.h>
#include <sync/sync.h>
#include <system/graphics.h>

#include "gralloc_priv.h"

/* what SurfaceFlinger leaves in hwc_layer_1_t::reserved */
struct slate_info {
    uint16_t width, height, stride, magic;
    uint32_t format;
};
#define SLATE_BUFFER 0x51A7
#define SLATE_DIM    0x51D1

#define MAX_TRACKED 24

struct n94_hwc {
    hwc_composer_device_1_t device;     /* first */
    const hwc_procs_t* procs;

    pthread_t vsync_thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool vsync_enabled;
    int64_t period_ns;

    int fb_fd;
    uint8_t* fb;
    size_t fb_len;
    int width, height, fb_stride;       /* fb_stride in bytes */
    bool fb_bgr;
    int dpi;
    uint32_t* back;                     /* width * height, bytes R G B x */
    bool blanked;
    bool all_gles;

    int gles_first, gles_last;          /* prepare()'s verdict for set() */

    /* the last frame composed, to tell what a new one changes */
    struct {
        buffer_handle_t handle;
        hwc_rect_t frame;
        hwc_frect_t crop;
        uint32_t transform;
        int32_t blending;
        uint32_t visible;               /* a hash of visibleRegionScreen */
        bool fresh;                     /* its buffer changed in this frame */
        bool clear_valid;               /* `handle` adds nothing inside `clear` */
        hwc_rect_t clear;
        uint16_t magic;
        uint8_t alpha;
    } prev[MAX_TRACKED];
    size_t prev_count;
    bool prev_valid;
    bool always_full;
    bool drew;                          /* draw_rect changed a pixel */

    /* counters */
    uint64_t frames, gles_frames;
    uint64_t compose_ns, present_ns;
    uint32_t last_compose_us, last_present_us, last_layers;
    uint32_t worst_us;
    uint64_t partial_frames, unchanged_frames, pixels;
    uint64_t yuv_draws, yuv_ns;
    uint64_t skipped_layers;

    uint32_t* line;                     /* one converted row of video */
    size_t line_cap;
    uint16_t* xmap;                     /* screen column -> source column */
};

static int64_t now_ns() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* ---- pixels ---------------------------------------------------------- */

/* c * a / 255, rounded, on the four bytes of c at once */
static inline uint32_t mul255(uint32_t c, uint32_t a) {
    uint32_t rb = (c & 0x00FF00FFu) * a + 0x00800080u;
    rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    uint32_t ag = ((c >> 8) & 0x00FF00FFu) * a + 0x00800080u;
    ag = (ag + ((ag >> 8) & 0x00FF00FFu)) & 0xFF00FF00u;
    return rb | ag;
}

static inline uint32_t add_sat(uint32_t a, uint32_t b) {
    /* per-byte saturating add */
    uint32_t rb = (a & 0x00FF00FFu) + (b & 0x00FF00FFu);
    uint32_t ag = ((a >> 8) & 0x00FF00FFu) + ((b >> 8) & 0x00FF00FFu);
    rb |= 0x01000100u - ((rb >> 8) & 0x00FF00FFu);
    ag |= 0x01000100u - ((ag >> 8) & 0x00FF00FFu);
    return (rb & 0x00FF00FFu) | ((ag & 0x00FF00FFu) << 8);
}

/* premultiplied source over destination, n pixels, both R G B A in memory;
 * false if the source was transparent throughout */
static bool blend_row(uint32_t* dst, const uint32_t* src, int n) {
    uint64_t seen = 0;
    while (n >= 8) {
        uint8x8x4_t s = vld4_u8((const uint8_t*)src);
        uint64_t a = vget_lane_u64(vreinterpret_u64_u8(s.val[3]), 0);
        seen |= a;
        if (a == ~0ULL) {
            memcpy(dst, src, 32);               /* opaque */
        } else if (a != 0) {
            uint8x8x4_t d = vld4_u8((const uint8_t*)dst);
            uint8x8_t inv = vmvn_u8(s.val[3]);
            for (int c = 0; c < 3; c++) {
                uint16x8_t t = vmull_u8(d.val[c], inv);
                uint8x8_t r = vraddhn_u16(t, vrshrq_n_u16(t, 8));
                d.val[c] = vqadd_u8(s.val[c], r);
            }
            vst4_u8((uint8_t*)dst, d);
        }                                       /* else transparent */
        src += 8; dst += 8; n -= 8;
    }
    while (n-- > 0) {
        uint32_t p = *src++;
        uint32_t a = p >> 24;
        seen |= a;
        if (a == 255) *dst = p;
        else if (a != 0) *dst = add_sat(p, mul255(*dst, 255 - a));
        dst++;
    }
    return seen != 0;
}

/* destination * (255 - a) / 255: a black layer of opacity a */
static void dim_row(uint32_t* dst, int n, uint8_t a) {
    if (a == 255) { memset(dst, 0, (size_t)n * 4); return; }
    uint8_t* p = (uint8_t*)dst;
    int bytes = n * 4;
    uint8x8_t inv = vdup_n_u8(255 - a);
    while (bytes >= 8) {
        uint16x8_t t = vmull_u8(vld1_u8(p), inv);
        vst1_u8(p, vraddhn_u16(t, vrshrq_n_u16(t, 8)));
        p += 8; bytes -= 8;
    }
    if (bytes > 0) *(uint32_t*)p = mul255(*(uint32_t*)p, 255 - a);
}

/* the buffer to the panel */
static void present_row(uint8_t* dst, const uint8_t* src, int n, bool bgr) {
    if (!bgr) { memcpy(dst, src, (size_t)n * 4); return; }
    while (n >= 16) {
        uint8x16x4_t p = vld4q_u8(src);
        uint8x16_t r = p.val[0];
        p.val[0] = p.val[2];
        p.val[2] = r;
        vst4q_u8(dst, p);
        src += 64; dst += 64; n -= 16;
    }
    while (n-- > 0) {
        dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3];
        src += 4; dst += 4;
    }
}

/* what a layer is drawn from */
struct source {
    const uint32_t* pixels;     /* NULL: a dim layer */
    int width, height, stride;  /* stride in pixels */
    uint32_t format;
    const uint8_t *y, *u, *v;   /* YV12: the planes (y NULL otherwise) */
    int cstride;                /* of u and v; stride is y's */
};

/* ---- video: Y'CbCr 4:2:0 to R G B X ----------------------------------- */

/* BT.601, limited range, six fractional bits */
static inline uint32_t yuv_px(int y, int u, int v) {
    const int c = (y < 16 ? 0 : y - 16) * 74;
    int r = c + 102 * v - 13056;
    int g = c + 9856 - 52 * v - 25 * u;
    int b = c + 129 * u - 16512;
    r = r < 0 ? 0 : (r + 32) >> 6; if (r > 255) r = 255;
    g = g < 0 ? 0 : (g + 32) >> 6; if (g > 255) g = 255;
    b = b < 0 ? 0 : (b + 32) >> 6; if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

/* columns [x0, x1) of one row into dst[0..]; x0 even */
static void yuv_row(uint32_t* dst, const uint8_t* y, const uint8_t* u, const uint8_t* v,
                    int x0, int x1) {
    int x = x0;
    const uint8x8_t k74 = vdup_n_u8(74), k102 = vdup_n_u8(102), k52 = vdup_n_u8(52),
                    k25 = vdup_n_u8(25), k129 = vdup_n_u8(129);
    const uint16x8_t o_r = vdupq_n_u16(13056), o_g = vdupq_n_u16(9856), o_b = vdupq_n_u16(16512);
    for (; x + 16 <= x1; x += 16) {
        const uint8x16_t yy = vqsubq_u8(vld1q_u8(y + x), vdupq_n_u8(16));
        const uint8x8_t u8 = vld1_u8(u + (x >> 1)), v8 = vld1_u8(v + (x >> 1));
        const uint8x8x2_t uu = vzip_u8(u8, u8), vv = vzip_u8(v8, v8);
        uint8x8_t r[2], g[2], b[2];
        for (int h = 0; h < 2; h++) {
            const uint16x8_t c = vmull_u8(h ? vget_high_u8(yy) : vget_low_u8(yy), k74);
            r[h] = vqrshrn_n_u16(vqsubq_u16(vaddq_u16(c, vmull_u8(vv.val[h], k102)), o_r), 6);
            g[h] = vqrshrn_n_u16(vqsubq_u16(vaddq_u16(c, o_g),
                    vaddq_u16(vmull_u8(vv.val[h], k52), vmull_u8(uu.val[h], k25))), 6);
            b[h] = vqrshrn_n_u16(vqsubq_u16(vaddq_u16(c, vmull_u8(uu.val[h], k129)), o_b), 6);
        }
        uint8x16x4_t o;
        o.val[0] = vcombine_u8(r[0], r[1]);
        o.val[1] = vcombine_u8(g[0], g[1]);
        o.val[2] = vcombine_u8(b[0], b[1]);
        o.val[3] = vdupq_n_u8(255);
        vst4q_u8((uint8_t*)(dst + (x - x0)), o);
    }
    for (; x < x1; x++) dst[x - x0] = yuv_px(y[x], u[x >> 1], v[x >> 1]);
}

/*
 * An upright, opaque video layer into `clip`.  Each source row that is
 * needed is converted once; a row of the screen that shows the same source
 * row as the one above is a copy of it.
 */
static bool draw_video(struct n94_hwc* c, const hwc_layer_1_t* l, const struct source* s,
                       hwc_rect_t clip) {
    const int w = clip.right - clip.left, h = clip.bottom - clip.top;
    const hwc_rect_t& f = l->displayFrame;
    const float cl = l->sourceCropf.left, ct = l->sourceCropf.top;
    const float sx = (l->sourceCropf.right - cl) / (f.right - f.left);
    const float sy = (l->sourceCropf.bottom - ct) / (f.bottom - f.top);
    const int maxx = s->width - 1, maxy = s->height - 1;
    if (w > c->width || maxx > 65535) return false;

    for (int x = 0; x < w; x++) {
        int ix = (int)(cl + (clip.left + x + 0.5f - f.left) * sx);
        c->xmap[x] = (uint16_t)(ix < 0 ? 0 : ix > maxx ? maxx : ix);
    }
    const int lo = c->xmap[0] & ~1, hi = c->xmap[w - 1] + 1;
    if ((size_t)(hi - lo) > c->line_cap) {
        free(c->line);
        c->line_cap = (size_t)(hi - lo + 63) & ~(size_t)63;
        if (posix_memalign((void**)&c->line, 64, c->line_cap * 4) != 0) {
            c->line = NULL; c->line_cap = 0;
            return false;
        }
    }
    const bool direct = c->xmap[0] == lo && c->xmap[w - 1] - c->xmap[0] == w - 1;
    const uint32_t* ln = c->line - lo;
    const uint16_t* xm = c->xmap;

    const int64_t t0 = now_ns();
    uint32_t* dst = c->back + (size_t)clip.top * c->width + clip.left;
    const uint32_t* above = NULL;
    int last = -1;
    for (int y = 0; y < h; y++, dst += c->width) {
        int iy = (int)(ct + (clip.top + y + 0.5f - f.top) * sy);
        if (iy < 0) iy = 0; else if (iy > maxy) iy = maxy;
        if (iy == last) {
            memcpy(dst, above, (size_t)w * 4);
        } else {
            const uint8_t* yr = s->y + (size_t)iy * s->stride;
            const uint8_t* ur = s->u + (size_t)(iy >> 1) * s->cstride;
            const uint8_t* vr = s->v + (size_t)(iy >> 1) * s->cstride;
            if (direct) {
                yuv_row(dst, yr, ur, vr, lo, hi);
            } else {
                yuv_row(c->line, yr, ur, vr, lo, hi);
                for (int x = 0; x < w; x++) dst[x] = ln[xm[x]];
            }
            last = iy;
        }
        above = dst;
    }
    c->yuv_draws++;
    c->yuv_ns += now_ns() - t0;
    return true;
}

/* ---- one layer ------------------------------------------------------- */

static bool format_ok(uint32_t f) {
    return f == HAL_PIXEL_FORMAT_RGBA_8888 || f == HAL_PIXEL_FORMAT_RGBX_8888 ||
           f == HAL_PIXEL_FORMAT_BGRA_8888;
}

/* can this layer be drawn here, and from what */
static bool layer_source(const hwc_layer_1_t* l, struct source* out) {
    struct slate_info info;
    memcpy(&info, l->reserved, sizeof(info));
    if (info.magic == SLATE_DIM) {
        memset(out, 0, sizeof(*out));
        return true;
    }
    if (info.magic != SLATE_BUFFER || !l->handle) return false;
    const private_handle_t* h = (const private_handle_t*)l->handle;
    if (private_handle_t::validate(l->handle) != 0 || !h->base) return false;
    if (info.width == 0 || info.height == 0 || info.stride < info.width) return false;
    memset(out, 0, sizeof(*out));
    if (h->format == HAL_PIXEL_FORMAT_YV12) {
        /* Y, then V, then U (gralloc.default's gralloc_alloc) */
        const size_t ys = (size_t)h->stride, cs = (ys / 2 + 15) & ~(size_t)15;
        const size_t crows = ((size_t)info.height + 1) / 2;
        if (h->width != info.width || h->height != info.height || ys < info.width) return false;
        if (ys * info.height + 2 * cs * crows > (size_t)h->size) return false;
        const uint8_t* base = (const uint8_t*)(uintptr_t)h->base;
        out->pixels = (const uint32_t*)base;
        out->y = base;
        out->v = base + ys * info.height;
        out->u = out->v + cs * crows;
        out->width = info.width;
        out->height = info.height;
        out->stride = (int)ys;
        out->cstride = (int)cs;
        out->format = HAL_PIXEL_FORMAT_YV12;
        return true;
    }
    if (!format_ok(info.format)) return false;
    if ((size_t)info.stride * info.height * 4 > (size_t)h->size) return false;
    out->pixels = (const uint32_t*)(uintptr_t)h->base;
    out->width = info.width;
    out->height = info.height;
    out->stride = info.stride;
    out->format = info.format;
    return true;
}

/*
 * Draw the part of a layer that falls in `clip` (already inside the screen
 * and the layer's displayFrame).  blending is the layer's, except that the
 * caller may force one for the framebuffer target.
 */
static void draw_rect(struct n94_hwc* c, const hwc_layer_1_t* l, const struct source* s,
                      int32_t blending, hwc_rect_t clip) {
    const int w = clip.right - clip.left, h = clip.bottom - clip.top;
    uint32_t* dst = c->back + (size_t)clip.top * c->width + clip.left;
    const uint8_t pa = l->planeAlpha;

    if (!s->pixels) {                           /* dim */
        if (pa == 0) return;
        c->drew = true;
        for (int y = 0; y < h; y++, dst += c->width) dim_row(dst, w, pa);
        return;
    }

    const hwc_rect_t& f = l->displayFrame;
    const int fw = f.right - f.left, fh = f.bottom - f.top;
    const float cl = l->sourceCropf.left, ct = l->sourceCropf.top;
    const float cw = l->sourceCropf.right - cl, ch = l->sourceCropf.bottom - ct;
    if (fw <= 0 || fh <= 0 || cw <= 0 || ch <= 0) return;

    const bool has_alpha = s->format == HAL_PIXEL_FORMAT_RGBA_8888 ||
                           s->format == HAL_PIXEL_FORMAT_BGRA_8888;
    const bool opaque = pa == 255 && (blending == HWC_BLENDING_NONE || !has_alpha);

    if (s->y && l->transform == 0 && pa == 255 && draw_video(c, l, s, clip)) {
        c->drew = true;
        return;
    }

    /* the common case: no scaling, no rotation, R G B A, whole-pixel crop */
    if (!s->y && l->transform == 0 && pa == 255 && s->format != HAL_PIXEL_FORMAT_BGRA_8888 &&
        (opaque || blending == HWC_BLENDING_PREMULT) &&
        fabsf(cw - fw) < 0.01f && fabsf(ch - fh) < 0.01f &&
        fabsf(cl - roundf(cl)) < 0.01f && fabsf(ct - roundf(ct)) < 0.01f) {
        const int sx = (int)roundf(cl) + (clip.left - f.left);
        const int sy = (int)roundf(ct) + (clip.top - f.top);
        if (sx >= 0 && sy >= 0 && sx + w <= s->width && sy + h <= s->height) {
            const uint32_t* src = s->pixels + (size_t)sy * s->stride + sx;
            if (opaque) {
                for (int y = 0; y < h; y++, dst += c->width, src += s->stride)
                    memcpy(dst, src, (size_t)w * 4);
                c->drew = true;
            } else {
                bool any = false;
                for (int y = 0; y < h; y++, dst += c->width, src += s->stride)
                    any |= blend_row(dst, src, w);
                if (any) c->drew = true;
            }
            return;
        }
    }

    /*
     * Everything else: scaled, rotated, flipped, BGRA, plane alpha,
     * non-premultiplied.  Nearest neighbour; the source position is an
     * affine function of the screen position, walked in 16.16.
     */
    c->drew = true;
    const uint32_t t = l->transform;
    float o[3][2];      /* source x,y at clip's first pixel, one right, one down */
    for (int k = 0; k < 3; k++) {
        float u = (clip.left + (k == 1) + 0.5f - f.left) / fw;
        float v = (clip.top + (k == 2) + 0.5f - f.top) / fh;
        float sx, sy;
        if (t & HAL_TRANSFORM_ROT_90) { sx = v; sy = 1.0f - u; } else { sx = u; sy = v; }
        if (t & HAL_TRANSFORM_FLIP_H) sx = 1.0f - sx;
        if (t & HAL_TRANSFORM_FLIP_V) sy = 1.0f - sy;
        o[k][0] = cl + sx * cw;
        o[k][1] = ct + sy * ch;
    }
    const int32_t dxx = (int32_t)lrintf((o[1][0] - o[0][0]) * 65536.0f);
    const int32_t dyx = (int32_t)lrintf((o[1][1] - o[0][1]) * 65536.0f);
    const float dxy = o[2][0] - o[0][0], dyy = o[2][1] - o[0][1];
    const int maxx = s->width - 1, maxy = s->height - 1;
    const bool bgra = s->format == HAL_PIXEL_FORMAT_BGRA_8888;
    const bool premult = blending == HWC_BLENDING_PREMULT;

    for (int y = 0; y < h; y++, dst += c->width) {
        int32_t fx = (int32_t)lrintf((o[0][0] + dxy * y) * 65536.0f);
        int32_t fy = (int32_t)lrintf((o[0][1] + dyy * y) * 65536.0f);
        for (int x = 0; x < w; x++, fx += dxx, fy += dyx) {
            int ix = fx >> 16, iy = fy >> 16;
            if (ix < 0) ix = 0; else if (ix > maxx) ix = maxx;
            if (iy < 0) iy = 0; else if (iy > maxy) iy = maxy;
            uint32_t p;
            if (s->y) {
                const size_t ci = (size_t)(iy >> 1) * s->cstride + (ix >> 1);
                p = yuv_px(s->y[(size_t)iy * s->stride + ix], s->u[ci], s->v[ci]);
            } else {
                p = s->pixels[(size_t)iy * s->stride + ix];
            }
            if (bgra) p = (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
            if (opaque) { dst[x] = p; continue; }
            uint32_t a = (has_alpha && blending != HWC_BLENDING_NONE) ? (p >> 24) : 255;
            if (premult) {
                if (pa != 255) { p = mul255(p, pa); a = (a * pa + 127) / 255; }
            } else {
                a = (a * pa + 127) / 255;
                p = mul255(p, a);
            }
            if (a == 255) dst[x] = p;
            else if (a != 0) dst[x] = add_sat(p, mul255(dst[x], 255 - a));
        }
    }
}

static inline bool intersect(hwc_rect_t* r, const hwc_rect_t& a, const hwc_rect_t& b) {
    r->left = a.left > b.left ? a.left : b.left;
    r->top = a.top > b.top ? a.top : b.top;
    r->right = a.right < b.right ? a.right : b.right;
    r->bottom = a.bottom < b.bottom ? a.bottom : b.bottom;
    return r->left < r->right && r->top < r->bottom;
}

static void draw_layer(struct n94_hwc* c, const hwc_layer_1_t* l, const struct source* s,
                       int32_t blending, const hwc_rect_t& dirty) {
    hwc_rect_t frame;
    if (!intersect(&frame, l->displayFrame, dirty)) return;
    if (l->acquireFenceFd >= 0) sync_wait(l->acquireFenceFd, 1000);
    if (l->visibleRegionScreen.numRects == 0 || !l->visibleRegionScreen.rects) {
        draw_rect(c, l, s, blending, frame);
        return;
    }
    for (size_t i = 0; i < l->visibleRegionScreen.numRects; i++) {
        hwc_rect_t clip;
        if (intersect(&clip, l->visibleRegionScreen.rects[i], frame))
            draw_rect(c, l, s, blending, clip);
    }
}

/* ---- the composer's interface ----------------------------------------- */

static int n94_prepare(hwc_composer_device_1_t* dev, size_t n, hwc_display_contents_1_t** displays) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    for (size_t d = 0; d < n; d++) {
        hwc_display_contents_1_t* list = displays[d];
        if (!list || list->numHwLayers == 0) continue;
        const size_t count = list->numHwLayers - 1;     /* the last is the target */
        if (d != HWC_DISPLAY_PRIMARY) {
            for (size_t i = 0; i < count; i++) list->hwLayers[i].compositionType = HWC_FRAMEBUFFER;
            continue;
        }
        if (list->flags & HWC_GEOMETRY_CHANGED) {
            c->all_gles = property_get_bool("debug.slate.hwc.gles", false);
            c->always_full = property_get_bool("debug.slate.hwc.full", false);
        }
        int first = -1, last = -1;
        for (size_t i = 0; i < count; i++) {
            const hwc_layer_1_t* l = &list->hwLayers[i];
            struct source s;
            bool ok = !c->all_gles && !(l->flags & HWC_SKIP_LAYER) &&
                      l->compositionType != HWC_SIDEBAND && l->compositionType != HWC_BACKGROUND &&
                      layer_source(l, &s);
            if (!ok) { if (first < 0) first = (int)i; last = (int)i; }
        }
        for (size_t i = 0; i < count; i++) {
            hwc_layer_1_t* l = &list->hwLayers[i];
            l->hints = 0;
            l->compositionType = (first >= 0 && (int)i >= first && (int)i <= last)
                    ? HWC_FRAMEBUFFER : HWC_OVERLAY;
        }
        c->gles_first = first;
        c->gles_last = last;
    }
    return 0;
}

static inline bool same_rect(const hwc_rect_t& a, const hwc_rect_t& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

static inline void grow(hwc_rect_t* r, const hwc_rect_t& a) {
    if (a.left >= a.right || a.top >= a.bottom) return;
    if (r->left >= r->right || r->top >= r->bottom) { *r = a; return; }
    if (a.left < r->left) r->left = a.left;
    if (a.top < r->top) r->top = a.top;
    if (a.right > r->right) r->right = a.right;
    if (a.bottom > r->bottom) r->bottom = a.bottom;
}

/*
 * What of the screen this frame changes, as one rectangle; false if
 * everything has to be drawn.  Remembers the frame for the next call.
 */
static bool changed_part(struct n94_hwc* c, hwc_display_contents_1_t* list, hwc_rect_t* out) {
    const size_t count = list->numHwLayers - 1;
    bool full = !c->prev_valid || c->always_full || (list->flags & HWC_GEOMETRY_CHANGED) ||
                count != c->prev_count || count > MAX_TRACKED || c->gles_first >= 0;
    hwc_rect_t dirty = { 0, 0, 0, 0 };

    for (size_t i = 0; i < count && i < MAX_TRACKED; i++) {
        const hwc_layer_1_t* l = &list->hwLayers[i];
        struct slate_info info;
        memcpy(&info, l->reserved, sizeof(info));
        uint32_t visible = (uint32_t)l->visibleRegionScreen.numRects * 2654435761u;
        for (size_t k = 0; k < l->visibleRegionScreen.numRects; k++) {
            const hwc_rect_t& r = l->visibleRegionScreen.rects[k];
            visible = (visible ^ (uint32_t)r.left) * 16777619u;
            visible = (visible ^ (uint32_t)r.top) * 16777619u;
            visible = (visible ^ (uint32_t)r.right) * 16777619u;
            visible = (visible ^ (uint32_t)r.bottom) * 16777619u;
        }
        auto& p = c->prev[i];
        if (!full && (!same_rect(p.frame, l->displayFrame) ||
                      memcmp(&p.crop, &l->sourceCropf, sizeof(p.crop)) != 0 ||
                      p.transform != l->transform || p.blending != l->blending ||
                      p.alpha != l->planeAlpha || p.magic != info.magic || p.visible != visible))
            full = true;

        bool fresh = true;
        if (!full && info.magic == SLATE_BUFFER) {
            /* which part of the buffer is new; numRects 0 is "all of it",
             * one empty rectangle is "none" */
            const hwc_region_t& d = l->surfaceDamage;
            const hwc_rect_t& f = l->displayFrame;
            const float cl = l->sourceCropf.left, ct = l->sourceCropf.top;
            const bool plain = l->transform == 0 &&
                    fabsf((l->sourceCropf.right - cl) - (f.right - f.left)) < 0.01f &&
                    fabsf((l->sourceCropf.bottom - ct) - (f.bottom - f.top)) < 0.01f &&
                    fabsf(cl - roundf(cl)) < 0.01f && fabsf(ct - roundf(ct)) < 0.01f;
            bool any = false, whole = d.numRects == 0 || !d.rects;
            for (size_t k = 0; !whole && k < d.numRects; k++) {
                const hwc_rect_t& r = d.rects[k];
                if (r.left >= r.right || r.top >= r.bottom) continue;
                any = true;
                if (!plain) { whole = true; break; }
                const int dx = f.left - (int)roundf(cl), dy = f.top - (int)roundf(ct);
                hwc_rect_t on_screen = { r.left + dx, r.top + dy, r.right + dx, r.bottom + dy }, clipped;
                if (intersect(&clipped, on_screen, f)) grow(&dirty, clipped);
            }
            /* another buffer with "nothing new" in it: not believed */
            if (!whole && !any && p.handle != l->handle) whole = true;
            if (whole) grow(&dirty, f);
            fresh = whole || any;
        }
        p.fresh = fresh;
        if (full || fresh) p.clear_valid = false;

        p.handle = l->handle;
        p.frame = l->displayFrame;
        p.crop = l->sourceCropf;
        p.transform = l->transform;
        p.blending = l->blending;
        p.alpha = l->planeAlpha;
        p.magic = info.magic;
        p.visible = visible;
    }
    c->prev_count = count;
    c->prev_valid = count <= MAX_TRACKED && c->gles_first < 0;
    if (full) return false;
    *out = dirty;
    return true;
}

static void compose(struct n94_hwc* c, hwc_display_contents_1_t* list) {
    const size_t count = list->numHwLayers - 1;
    const hwc_layer_1_t* target = &list->hwLayers[count];
    const int64_t t0 = now_ns();
    const hwc_rect_t screen = { 0, 0, c->width, c->height };

    hwc_rect_t dirty;
    bool tracked = true;                /* c->prev describes this frame's layers */
    if (!changed_part(c, list, &dirty)) {
        dirty = screen;
        tracked = c->prev_valid;
    } else {
        hwc_rect_t clipped;
        if (!intersect(&clipped, dirty, screen)) {
            /* nothing on the screen changed: the panel already shows it */
            c->frames++;
            c->unchanged_frames++;
            return;
        }
        dirty = clipped;
        c->partial_frames++;
    }
    const int dw = dirty.right - dirty.left, dh = dirty.bottom - dirty.top;

    /* black wherever no layer is, unless the lowest layer is opaque and
     * covers the screen (then every pixel is its or an opaque layer's above) */
    bool covered = false;
    if (count > 0 && c->gles_first != 0) {
        const hwc_layer_1_t* l = &list->hwLayers[0];
        struct source s;
        covered = layer_source(l, &s) && s.pixels && l->planeAlpha == 255 &&
                  (l->blending == HWC_BLENDING_NONE || s.format == HAL_PIXEL_FORMAT_RGBX_8888 || s.y) &&
                  l->displayFrame.left <= dirty.left && l->displayFrame.top <= dirty.top &&
                  l->displayFrame.right >= dirty.right && l->displayFrame.bottom >= dirty.bottom;
    }
    if (!covered) {
        uint32_t* row = c->back + (size_t)dirty.top * c->width + dirty.left;
        for (int y = 0; y < dh; y++, row += c->width) memset(row, 0, (size_t)dw * 4);
    }

    bool target_done = false;
    for (size_t i = 0; i < count; i++) {
        const hwc_layer_1_t* l = &list->hwLayers[i];
        struct source s;
        if (l->compositionType == HWC_OVERLAY) {
            if (!layer_source(l, &s)) continue;
            /*
             * A window that did not change and added nothing to this part
             * of the screen the last time (the transparent window over a
             * video, typically) is not read again.
             */
            hwc_rect_t part;
            if (!intersect(&part, l->displayFrame, dirty)) continue;
            if (i < MAX_TRACKED && tracked) {
                auto& p = c->prev[i];
                if (p.clear_valid && !p.fresh && p.handle == l->handle &&
                    p.clear.left <= part.left && p.clear.top <= part.top &&
                    p.clear.right >= part.right && p.clear.bottom >= part.bottom) {
                    c->skipped_layers++;
                    continue;
                }
                c->drew = false;
                draw_layer(c, l, &s, l->blending, dirty);
                p.clear_valid = !c->drew;
                p.clear = part;
            } else {
                draw_layer(c, l, &s, l->blending, dirty);
            }
        } else if (!target_done) {
            /* what SurfaceFlinger drew with GL, at the place of the lowest
             * layer it drew: the screen's size, R G B A, premultiplied,
             * transparent where it drew nothing */
            target_done = true;
            const private_handle_t* h = (const private_handle_t*)target->handle;
            if (h && private_handle_t::validate(target->handle) == 0 && h->base &&
                (size_t)h->size >= (size_t)c->width * c->height * 4) {
                memset(&s, 0, sizeof(s));
                s.pixels = (const uint32_t*)(uintptr_t)h->base;
                s.width = s.stride = c->width;
                s.height = c->height;
                s.format = HAL_PIXEL_FORMAT_RGBA_8888;
                draw_layer(c, target, &s, i == 0 ? HWC_BLENDING_NONE : HWC_BLENDING_PREMULT, dirty);
            }
        }
    }
    const int64_t t1 = now_ns();

    const uint8_t* src = (const uint8_t*)(c->back + (size_t)dirty.top * c->width + dirty.left);
    uint8_t* dst = c->fb + (size_t)dirty.top * c->fb_stride + (size_t)dirty.left * 4;
    for (int y = 0; y < dh; y++, src += c->width * 4, dst += c->fb_stride)
        present_row(dst, src, dw, c->fb_bgr);
    const int64_t t2 = now_ns();

    c->frames++;
    c->pixels += (uint64_t)dw * dh;
    if (c->gles_first >= 0) c->gles_frames++;
    c->compose_ns += t1 - t0;
    c->present_ns += t2 - t1;
    c->last_compose_us = (uint32_t)((t1 - t0) / 1000);
    c->last_present_us = (uint32_t)((t2 - t1) / 1000);
    c->last_layers = (uint32_t)count;
    if ((uint32_t)((t2 - t0) / 1000) > c->worst_us) c->worst_us = (uint32_t)((t2 - t0) / 1000);
}

static int n94_set(hwc_composer_device_1_t* dev, size_t n, hwc_display_contents_1_t** displays) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    for (size_t d = 0; d < n; d++) {
        hwc_display_contents_1_t* list = displays[d];
        if (!list) continue;
        if (d == HWC_DISPLAY_PRIMARY && list->numHwLayers > 0) {
            if (!c->blanked) compose(c, list);
            else c->prev_valid = false;         /* a frame the panel never got */
        }
        for (size_t i = 0; i < list->numHwLayers; i++) {
            hwc_layer_1_t* l = &list->hwLayers[i];
            if (l->acquireFenceFd >= 0) { close(l->acquireFenceFd); l->acquireFenceFd = -1; }
            l->releaseFenceFd = -1;
        }
        if (list->outbufAcquireFenceFd >= 0) { close(list->outbufAcquireFenceFd); list->outbufAcquireFenceFd = -1; }
        list->retireFenceFd = -1;
    }
    return 0;
}

static void* vsync_loop(void* arg) {
    struct n94_hwc* c = (struct n94_hwc*)arg;
    setpriority(PRIO_PROCESS, 0, HAL_PRIORITY_URGENT_DISPLAY);
    for (;;) {
        pthread_mutex_lock(&c->lock);
        while (!c->vsync_enabled) pthread_cond_wait(&c->cond, &c->lock);
        pthread_mutex_unlock(&c->lock);

        const int64_t next = (now_ns() / c->period_ns + 1) * c->period_ns;
        struct timespec t = { (time_t)(next / 1000000000LL), (long)(next % 1000000000LL) };
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) { }

        pthread_mutex_lock(&c->lock);
        const bool on = c->vsync_enabled;
        pthread_mutex_unlock(&c->lock);
        if (on && c->procs && c->procs->vsync) c->procs->vsync(c->procs, HWC_DISPLAY_PRIMARY, next);
    }
    return NULL;
}

static int n94_event_control(hwc_composer_device_1_t* dev, int, int event, int enabled) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    if (event != HWC_EVENT_VSYNC) return -EINVAL;
    pthread_mutex_lock(&c->lock);
    c->vsync_enabled = enabled != 0;
    pthread_cond_signal(&c->cond);
    pthread_mutex_unlock(&c->lock);
    return 0;
}

static int n94_set_power_mode(hwc_composer_device_1_t* dev, int disp, int mode) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    if (disp != HWC_DISPLAY_PRIMARY) return -EINVAL;
    c->blanked = mode == HWC_POWER_MODE_OFF;
    /* the backlight is the lights HAL's; leave nothing readable behind it */
    if (c->blanked) memset(c->fb, 0, (size_t)c->fb_stride * c->height);
    c->prev_valid = false;
    return 0;
}

static int n94_query(hwc_composer_device_1_t* dev, int what, int* value) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    switch (what) {
        case HWC_BACKGROUND_LAYER_SUPPORTED: *value = 0; return 0;
        case HWC_VSYNC_PERIOD: *value = (int)c->period_ns; return 0;
        case HWC_DISPLAY_TYPES_SUPPORTED: *value = HWC_DISPLAY_PRIMARY_BIT; return 0;
    }
    return -EINVAL;
}

static void n94_register_procs(hwc_composer_device_1_t* dev, hwc_procs_t const* procs) {
    ((struct n94_hwc*)dev)->procs = procs;
}

static int n94_get_display_configs(hwc_composer_device_1_t*, int disp, uint32_t* configs, size_t* num) {
    if (disp != HWC_DISPLAY_PRIMARY) return -EINVAL;
    if (*num == 0) return 0;
    configs[0] = 0;
    *num = 1;
    return 0;
}

static int n94_get_display_attributes(hwc_composer_device_1_t* dev, int disp, uint32_t,
                                      const uint32_t* attributes, int32_t* values) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    if (disp != HWC_DISPLAY_PRIMARY) return -EINVAL;
    for (int i = 0; attributes[i] != HWC_DISPLAY_NO_ATTRIBUTE; i++) {
        switch (attributes[i]) {
            case HWC_DISPLAY_VSYNC_PERIOD: values[i] = (int32_t)c->period_ns; break;
            case HWC_DISPLAY_WIDTH: values[i] = c->width; break;
            case HWC_DISPLAY_HEIGHT: values[i] = c->height; break;
            case HWC_DISPLAY_DPI_X:
            case HWC_DISPLAY_DPI_Y: values[i] = c->dpi * 1000; break;
            default: values[i] = 0; break;
        }
    }
    return 0;
}

static int n94_get_active_config(hwc_composer_device_1_t*, int disp) {
    return disp == HWC_DISPLAY_PRIMARY ? 0 : -EINVAL;
}

static int n94_set_active_config(hwc_composer_device_1_t*, int disp, int index) {
    return (disp == HWC_DISPLAY_PRIMARY && index == 0) ? 0 : -EINVAL;
}

static void n94_dump(hwc_composer_device_1_t* dev, char* buff, int len) {
    struct n94_hwc* c = (struct n94_hwc*)dev;
    const uint64_t f = c->frames ? c->frames : 1;
    snprintf(buff, len,
             "hwcomposer.n94: CPU composition onto %dx%d %s, vsync %.1f Hz\n"
             "  frames=%llu (with GL layers: %llu; partial: %llu; nothing to draw: %llu; mean area %llu%% of the screen)\n"
             "  mean: compose %llu us + present %llu us; last: %u + %u us, %u layers; worst frame %u us\n"
             "  video: %llu rectangles converted, mean %llu us; unchanged transparent layers not read: %llu\n",
             c->width, c->height, c->fb_bgr ? "BGRX" : "RGBX", 1e9 / c->period_ns,
             (unsigned long long)c->frames, (unsigned long long)c->gles_frames,
             (unsigned long long)c->partial_frames, (unsigned long long)c->unchanged_frames,
             (unsigned long long)(c->pixels * 100 / f / ((uint64_t)c->width * c->height)),
             (unsigned long long)(c->compose_ns / f / 1000), (unsigned long long)(c->present_ns / f / 1000),
             c->last_compose_us, c->last_present_us, c->last_layers, c->worst_us,
             (unsigned long long)c->yuv_draws,
             (unsigned long long)(c->yuv_ns / (c->yuv_draws ? c->yuv_draws : 1) / 1000),
             (unsigned long long)c->skipped_layers);
}

static int n94_close(hw_device_t* dev) {
    /* SurfaceFlinger never closes its composer; the vsync thread stays */
    (void)dev;
    return 0;
}

static int n94_open(const struct hw_module_t* module, const char* name, struct hw_device_t** device) {
    if (strcmp(name, HWC_HARDWARE_COMPOSER)) return -EINVAL;
    if (!property_get_bool("debug.slate.hwc", true)) {
        ALOGW("debug.slate.hwc=0: not used, SurfaceFlinger composes with GL");
        return -ENODEV;
    }

    int fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) { ALOGE("no framebuffer device: %s", strerror(errno)); return -errno; }
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0 || ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        ALOGE("framebuffer ioctls: %s", strerror(errno));
        close(fd);
        return -EIO;
    }
    if (var.bits_per_pixel != 32 || (var.red.offset != 16 && var.red.offset != 0) ||
        var.green.offset != 8 || var.xres == 0 || var.yres == 0) {
        ALOGE("framebuffer is not 32-bit RGB (%u bpp, red at %u): not used",
              var.bits_per_pixel, var.red.offset);
        close(fd);
        return -ENODEV;
    }
    const size_t len = (size_t)fix.line_length * var.yres;
    void* fb = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) {
        ALOGE("framebuffer mmap: %s", strerror(errno));
        close(fd);
        return -EIO;
    }
    void* back = NULL;
    if (posix_memalign(&back, 64, (size_t)var.xres * var.yres * 4) != 0) {
        munmap(fb, len);
        close(fd);
        return -ENOMEM;
    }
    memset(back, 0, (size_t)var.xres * var.yres * 4);

    struct n94_hwc* c = (struct n94_hwc*)calloc(1, sizeof(*c));
    if (!c) { free(back); munmap(fb, len); close(fd); return -ENOMEM; }
    c->fb_fd = fd;
    c->fb = (uint8_t*)fb;
    c->fb_len = len;
    c->width = (int)var.xres;
    c->height = (int)var.yres;
    c->fb_stride = (int)fix.line_length;
    c->fb_bgr = var.red.offset == 16;
    c->back = (uint32_t*)back;
    c->xmap = (uint16_t*)calloc(var.xres, sizeof(uint16_t));
    c->dpi = property_get_int32("ro.sf.lcd_density", 160);
    int fps = property_get_int32("ro.slate.hwc.fps", 30);
    fps = property_get_int32("debug.slate.hwc.fps", fps);
    if (fps < 5) fps = 5;
    if (fps > 60) fps = 60;
    c->period_ns = 1000000000LL / fps;
    c->gles_first = c->gles_last = -1;
    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->cond, NULL);

    c->device.common.tag = HARDWARE_DEVICE_TAG;
    c->device.common.version = HWC_DEVICE_API_VERSION_1_5;
    c->device.common.module = const_cast<hw_module_t*>(module);
    c->device.common.close = n94_close;
    c->device.prepare = n94_prepare;
    c->device.set = n94_set;
    c->device.eventControl = n94_event_control;
    c->device.setPowerMode = n94_set_power_mode;
    c->device.query = n94_query;
    c->device.registerProcs = n94_register_procs;
    c->device.dump = n94_dump;
    c->device.getDisplayConfigs = n94_get_display_configs;
    c->device.getDisplayAttributes = n94_get_display_attributes;
    c->device.getActiveConfig = n94_get_active_config;
    c->device.setActiveConfig = n94_set_active_config;

    if (pthread_create(&c->vsync_thread, NULL, vsync_loop, c) != 0) {
        ALOGE("vsync thread: %s", strerror(errno));
        free(back); munmap(fb, len); close(fd); free(c);
        return -EAGAIN;
    }
    ALOGI("composing on the CPU: %dx%d, %s, line %d bytes, vsync %d Hz",
          c->width, c->height, c->fb_bgr ? "BGRX" : "RGBX", c->fb_stride, fps);
    *device = &c->device.common;
    return 0;
}

static struct hw_module_methods_t n94_methods = { .open = n94_open };

hwc_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = HWC_MODULE_API_VERSION_0_1,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = HWC_HARDWARE_MODULE_ID,
        .name = "Slate K93 CPU composer",
        .author = "Project Cascadia",
        .methods = &n94_methods,
    }
};
