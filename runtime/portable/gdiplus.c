/* GDI+ (gdiplus.dll), the part Community Edition uses to scale: a bitmap over pixels in memory
 * (GdipCreateBitmapFromScan0), a Graphics on another such bitmap, and GdipDrawImageRectRectI from
 * one to the other with an interpolation mode. Nearest-neighbour or bilinear; 16 bits (555, 565,
 * and 1555 with a bit of alpha, as CE's button ends have), 24 and 32 bits (with or without alpha).
 * An image with alpha is blended over what it is drawn on (filtered premultiplied, as GDI+ does).
 *
 * Images and graphics are handles here (the game only passes them back). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evn.h"
#include "gdi.h"
#include "gthread.h"
#include "gwin.h"
#include "thunk.h"

#define Ok 0u
#define InvalidParameter 2u
#define OutOfMemory 3u
#define NotImplemented 6u

#define HANDLE_BASE 0x6D000000u
#define MAX_OBJ 256

typedef struct GpObj
{
    int used, graphics;
    GBitmap bmp;    /* an image */
    int owned;      /* bmp.bits is ours */
    int image;      /* a graphics: the image it draws on */
    int interp, pixel_offset;
    int alpha;      /* an image: ALPHA_* */
} GpObj;

enum { ALPHA_NONE, ALPHA_1555, ALPHA_ARGB, ALPHA_PARGB };

static GpObj g_gp[MAX_OBJ];

static GpObj* gp(uint32_t h, int graphics)
{
    uint32_t i = h - HANDLE_BASE;
    return i < MAX_OBJ && g_gp[i].used && g_gp[i].graphics == graphics ? &g_gp[i] : NULL;
}

static uint32_t gp_new(int graphics)
{
    for (int i = 1; i < MAX_OBJ; ++i)
        if (!g_gp[i].used)
        {
            memset(&g_gp[i], 0, sizeof g_gp[i]);
            g_gp[i].used = 1, g_gp[i].graphics = graphics;
            return HANDLE_BASE + (uint32_t)i;
        }
    return 0;
}

/* PixelFormat values: bits per pixel in bits 8..15; *alpha the kind of alpha it has */
static int format_bits(uint32_t pf, uint32_t masks[3], int* alpha)
{
    *alpha = pf == 0x00061007 ? ALPHA_1555 : pf == 0x0026200A ? ALPHA_ARGB : pf == 0x000E200B ? ALPHA_PARGB : ALPHA_NONE;
    switch (pf)
    {
    case 0x00061007:                                                                      /* 16bppARGB1555 */
    case 0x00021005: masks[0] = 0x7C00, masks[1] = 0x03E0, masks[2] = 0x001F; return 16; /* 16bppRGB555 */
    case 0x00021006: masks[0] = 0xF800, masks[1] = 0x07E0, masks[2] = 0x001F; return 16; /* 16bppRGB565 */
    case 0x00021808: masks[0] = 0xFF0000, masks[1] = 0xFF00, masks[2] = 0xFF; return 24;   /* 24bppRGB */
    case 0x00022009:                                                                      /* 32bppRGB */
    case 0x0026200A:                                                                      /* 32bppARGB */
    case 0x000E200B: masks[0] = 0xFF0000, masks[1] = 0xFF00, masks[2] = 0xFF; return 32;   /* 32bppPARGB */
    default: return 0;
    }
}

/* GdiplusStartup(&token, input*, output*) */
static void sh_GdiplusStartup(Guest* g)
{
    if (ARG(0))
        wr32(ARG(0), 1);
    if (ARG(2) && ARG(1) && rd32(ARG(1) + 8)) /* SuppressBackgroundThread: the hooks are the caller's to call */
    {
        wr32(ARG(2), thunk_for("gdiplus.dll", "NotificationHook"));
        wr32(ARG(2) + 4, thunk_for("gdiplus.dll", "NotificationUnhook"));
    }
    RET(Ok, 3);
}

static void sh_NotificationHook(Guest* g)
{
    if (ARG(0))
        wr32(ARG(0), 1);
    RET(Ok, 1);
}
static void sh_NotificationUnhook(Guest* g) { RET(0, 1); }

static void sh_GdipAlloc(Guest* g) { RET(gheap_alloc(ARG(0) ? ARG(0) : 1, 0), 1); }
static void sh_GdipFree(Guest* g)
{
    if (ARG(0))
        gheap_free(ARG(0));
    RET(0, 1);
}

/* GdipCreateBitmapFromScan0(w, h, stride, format, scan0, &bitmap): over scan0 when given (a
 * negative stride: rows going up), else storage of its own */
static void sh_GdipCreateBitmapFromScan0(Guest* g)
{
    int32_t w = (int32_t)ARG(0), h = (int32_t)ARG(1), stride = (int32_t)ARG(2);
    uint32_t masks[3] = { 0 };
    int alpha;
    int bpp = format_bits(ARG(3), masks, &alpha);
    if (!bpp || w <= 0 || h <= 0 || !ARG(5))
    {
        rt_log("[gdiplus] CreateBitmapFromScan0 %d x %d, format %08x: not supported\n", w, h, ARG(3));
        RET(InvalidParameter, 6);
    }
    uint32_t hb = gp_new(0);
    if (!hb)
        RET(OutOfMemory, 6);
    GpObj* o = &g_gp[hb - HANDLE_BASE];
    GBitmap* b = &o->bmp;
    o->alpha = alpha;
    b->w = w, b->h = h, b->bpp = bpp, b->dib = 1;
    memcpy(b->masks, masks, sizeof b->masks);
    if (ARG(4))
    {
        if (stride < 0) /* row 0 at scan0, the rows below it at lower addresses */
            b->bits = ARG(4) - (uint32_t)((h - 1) * -stride), b->stride = -stride, b->bottom_up = 1;
        else
            b->bits = ARG(4), b->stride = stride;
    }
    else
    {
        b->stride = ((w * bpp / 8) + 3) & ~3;
        b->bits = gheap_alloc((uint32_t)(b->stride * h), 1);
        o->owned = 1;
    }
    wr32(ARG(5), hb);
    RET(Ok, 6);
}

static void sh_GdipCloneImage(Guest* g)
{
    GpObj* s = gp(ARG(0), 0);
    if (!s || !ARG(1))
        RET(InvalidParameter, 2);
    uint32_t hb = gp_new(0);
    if (!hb)
        RET(OutOfMemory, 2);
    GpObj* o = &g_gp[hb - HANDLE_BASE];
    o->bmp = s->bmp;
    o->alpha = s->alpha;
    o->bmp.bottom_up = 0;
    o->bmp.stride = ((s->bmp.w * s->bmp.bpp / 8) + 3) & ~3;
    o->bmp.bits = gheap_alloc((uint32_t)(o->bmp.stride * o->bmp.h), 0);
    o->owned = 1;
    for (int32_t y = 0; y < o->bmp.h; ++y)
        memcpy(GUEST_PTR(o->bmp.bits + (uint32_t)(y * o->bmp.stride)),
            GUEST_PTR(s->bmp.bits + (uint32_t)((s->bmp.bottom_up ? s->bmp.h - 1 - y : y) * s->bmp.stride)),
            (size_t)(o->bmp.w * o->bmp.bpp / 8));
    wr32(ARG(1), hb);
    RET(Ok, 2);
}

static void sh_GdipDisposeImage(Guest* g)
{
    GpObj* o = gp(ARG(0), 0);
    if (!o)
        RET(InvalidParameter, 1);
    if (o->owned)
        gheap_free(o->bmp.bits);
    o->used = 0;
    RET(Ok, 1);
}

static void sh_GdipGetImageGraphicsContext(Guest* g)
{
    if (!gp(ARG(0), 0) || !ARG(1))
        RET(InvalidParameter, 2);
    uint32_t h = gp_new(1);
    if (!h)
        RET(OutOfMemory, 2);
    g_gp[h - HANDLE_BASE].image = (int)(ARG(0) - HANDLE_BASE);
    wr32(ARG(1), h);
    RET(Ok, 2);
}

static void sh_GdipDeleteGraphics(Guest* g)
{
    GpObj* o = gp(ARG(0), 1);
    if (o)
        o->used = 0;
    RET(o ? Ok : InvalidParameter, 1);
}

static void sh_GdipSetInterpolationMode(Guest* g)
{
    GpObj* o = gp(ARG(0), 1);
    if (o)
        o->interp = (int)ARG(1);
    RET(o ? Ok : InvalidParameter, 2);
}

static void sh_GdipSetPixelOffsetMode(Guest* g)
{
    GpObj* o = gp(ARG(0), 1);
    if (o)
        o->pixel_offset = (int)ARG(1);
    RET(o ? Ok : InvalidParameter, 2);
}

static inline uint32_t premultiply(uint32_t v)
{
    uint32_t a = v >> 24;
    if (a == 255)
        return v;
    uint32_t rb = ((v & 0xFF00FF) * a + 0x800080) >> 8 & 0xFF00FF;
    uint32_t gg = ((v & 0x00FF00) * a + 0x008000) >> 8 & 0x00FF00;
    return (a << 24) | rb | gg;
}

/* one row of a bitmap as 0xAARRGGBB, premultiplied (alpha 255 for an image without it) */
static void read_row(const GBitmap* b, int alpha, int32_t y, int32_t x0, int32_t n, uint32_t* out)
{
    const unsigned char* p = GUEST_PTR(b->bits + (uint32_t)((b->bottom_up ? b->h - 1 - y : y) * b->stride));
    if (b->bpp == 32)
        for (int32_t i = 0; i < n; ++i)
        {
            uint32_t v;
            memcpy(&v, p + 4 * (x0 + i), 4);
            out[i] = alpha == ALPHA_PARGB ? v : alpha == ALPHA_ARGB ? premultiply(v) : v | 0xFF000000u;
        }
    else if (b->bpp == 24)
        for (int32_t i = 0; i < n; ++i)
            out[i] = ((uint32_t)p[3 * (x0 + i) + 2] << 16) | ((uint32_t)p[3 * (x0 + i) + 1] << 8) | p[3 * (x0 + i)];
    else if (b->masks[1] == 0x07E0)
        for (int32_t i = 0; i < n; ++i)
        {
            uint32_t v = (uint32_t)p[2 * (x0 + i)] | ((uint32_t)p[2 * (x0 + i) + 1] << 8);
            uint32_t r = (v >> 11) & 31, gg = (v >> 5) & 63, bb = v & 31;
            out[i] = (((r << 3) | (r >> 2)) << 16) | (((gg << 2) | (gg >> 4)) << 8) | ((bb << 3) | (bb >> 2));
        }
    else
        for (int32_t i = 0; i < n; ++i)
        {
            uint32_t v = (uint32_t)p[2 * (x0 + i)] | ((uint32_t)p[2 * (x0 + i) + 1] << 8);
            uint32_t r = (v >> 10) & 31, gg = (v >> 5) & 31, bb = v & 31;
            out[i] = (((r << 3) | (r >> 2)) << 16) | (((gg << 3) | (gg >> 2)) << 8) | ((bb << 3) | (bb >> 2));
            out[i] = alpha != ALPHA_1555 || (v & 0x8000) ? out[i] | 0xFF000000u : 0; /* a clear pixel */
        }
    if (b->bpp == 24 || (b->bpp == 16 && b->masks[1] == 0x07E0))
        for (int32_t i = 0; i < n; ++i)
            out[i] |= 0xFF000000u;
}

/* the destination's pixel as 0x00RRGGBB */
static uint32_t read_px(const GBitmap* b, const unsigned char* row, int32_t x)
{
    uint32_t v;
    if (b->bpp == 32)
        memcpy(&v, row + 4 * x, 4);
    else if (b->bpp == 24)
        v = ((uint32_t)row[3 * x + 2] << 16) | ((uint32_t)row[3 * x + 1] << 8) | row[3 * x];
    else
    {
        uint32_t w = (uint32_t)row[2 * x] | ((uint32_t)row[2 * x + 1] << 8), r, gg, bb;
        if (b->masks[1] == 0x07E0)
            r = (w >> 11) & 31, gg = (w >> 5) & 63, bb = w & 31, gg = (gg << 2) | (gg >> 4);
        else
            r = (w >> 10) & 31, gg = (w >> 5) & 31, bb = w & 31, gg = (gg << 3) | (gg >> 2);
        v = (((r << 3) | (r >> 2)) << 16) | (gg << 8) | ((bb << 3) | (bb >> 2));
    }
    return v & 0xFFFFFF;
}

static void write_px(GBitmap* b, unsigned char* row, int32_t x, uint32_t rgb)
{
    if (b->bpp == 32)
    {
        uint32_t v = rgb | 0xFF000000u;
        memcpy(row + 4 * x, &v, 4);
    }
    else if (b->bpp == 24)
        row[3 * x] = (unsigned char)rgb, row[3 * x + 1] = (unsigned char)(rgb >> 8), row[3 * x + 2] = (unsigned char)(rgb >> 16);
    else
    {
        uint32_t r = (rgb >> 16) & 0xFF, gg = (rgb >> 8) & 0xFF, bb = rgb & 0xFF, v;
        if (b->masks[1] == 0x07E0)
            v = ((r >> 3) << 11) | ((gg >> 2) << 5) | (bb >> 3);
        else
            v = ((r >> 3) << 10) | ((gg >> 3) << 5) | (bb >> 3);
        row[2 * x] = (unsigned char)v, row[2 * x + 1] = (unsigned char)(v >> 8);
    }
}

static inline uint32_t lerp_argb(uint32_t a, uint32_t b, uint32_t f) /* f in 0..256 */
{
    uint32_t rb = (((a & 0xFF00FF) * (256 - f) + (b & 0xFF00FF) * f) >> 8) & 0xFF00FF;
    uint32_t ag = (((a >> 8) & 0xFF00FF) * (256 - f) + ((b >> 8) & 0xFF00FF) * f) & 0xFF00FF00;
    return ag | rb;
}

/* a premultiplied pixel over an opaque one */
static inline uint32_t over(uint32_t src, uint32_t dst)
{
    uint32_t k = 255 - (src >> 24);
    uint32_t rb = ((dst & 0xFF00FF) * k + 0x800080) >> 8 & 0xFF00FF;
    uint32_t gg = ((dst & 0x00FF00) * k + 0x008000) >> 8 & 0x00FF00;
    return ((src & 0xFFFFFF) + (rb | gg)) & 0xFFFFFF;
}

/* GdipDrawImageRectRectI(graphics, image, dx, dy, dw, dh, sx, sy, sw, sh, unit, attributes,
 * abort callback, callback data) */
static void sh_GdipDrawImageRectRectI(Guest* g)
{
    GpObj* gr = gp(ARG(0), 1);
    GpObj* im = gp(ARG(1), 0);
    if (!gr || !im || !g_gp[gr->image].used)
        RET(InvalidParameter, 14);
    GBitmap* d = &g_gp[gr->image].bmp;
    const GBitmap* s = &im->bmp;
    int32_t dx = (int32_t)ARG(2), dy = (int32_t)ARG(3), dw = (int32_t)ARG(4), dh = (int32_t)ARG(5);
    int32_t sx = (int32_t)ARG(6), sy = (int32_t)ARG(7), sw = (int32_t)ARG(8), sh = (int32_t)ARG(9);
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        RET(Ok, 14);
    int nearest = gr->interp == 5; /* InterpolationModeNearestNeighbor */
    int32_t x0 = dx < 0 ? 0 : dx, x1 = dx + dw > d->w ? d->w : dx + dw;
    int32_t y0 = dy < 0 ? 0 : dy, y1 = dy + dh > d->h ? d->h : dy + dh;
    if (x0 >= x1 || y0 >= y1)
        RET(Ok, 14);
    /* the source columns each destination column samples (16.8 fixed point, pixel centres) */
    int32_t n = x1 - x0;
    int32_t* cx = (int32_t*)malloc(sizeof(int32_t) * (size_t)n);
    uint32_t* row_a = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)(sw + 1));
    uint32_t* row_b = (uint32_t*)malloc(sizeof(uint32_t) * (size_t)(sw + 1));
    for (int32_t i = 0; i < n; ++i)
    {
        double f = ((double)(x0 + i - dx) + 0.5) * sw / dw - (nearest ? 0.0 : 0.5);
        if (f < 0)
            f = 0;
        cx[i] = (int32_t)(f * 256.0);
        if (nearest)
            cx[i] &= ~0xFF;
        if ((cx[i] >> 8) >= sw)
            cx[i] = (sw - 1) << 8;
    }
    int32_t cached_a = -1, cached_b = -1;
    for (int32_t y = y0; y < y1; ++y)
    {
        double f = ((double)(y - dy) + 0.5) * sh / dh - (nearest ? 0.0 : 0.5);
        if (f < 0)
            f = 0;
        int32_t fy = (int32_t)(f * 256.0);
        int32_t ya = fy >> 8, yb = ya + 1;
        uint32_t wy = nearest ? 0 : (uint32_t)(fy & 0xFF);
        if (ya >= sh)
            ya = sh - 1;
        if (yb >= sh)
            yb = sh - 1;
        if (sy + ya >= s->h || sy + ya < 0)
            continue;
        if (yb + sy >= s->h)
            yb = ya;
        if (cached_a != ya)
        {
            if (cached_b == ya)
            {
                uint32_t* t = row_a;
                row_a = row_b, row_b = t;
                cached_a = ya, cached_b = -1;
            }
            else
            {
                read_row(s, im->alpha, sy + ya, sx, sw, row_a);
                cached_a = ya;
            }
            row_a[sw] = row_a[sw - 1];
        }
        if (wy && cached_b != yb)
        {
            read_row(s, im->alpha, sy + yb, sx, sw, row_b);
            row_b[sw] = row_b[sw - 1];
            cached_b = yb;
        }
        unsigned char* out = GUEST_PTR(d->bits + (uint32_t)((d->bottom_up ? d->h - 1 - y : y) * d->stride));
        for (int32_t i = 0; i < n; ++i)
        {
            int32_t xa = cx[i] >> 8;
            uint32_t wx = (uint32_t)(cx[i] & 0xFF);
            uint32_t v = wx ? lerp_argb(row_a[xa], row_a[xa + 1], wx) : row_a[xa];
            if (wy)
            {
                uint32_t v2 = wx ? lerp_argb(row_b[xa], row_b[xa + 1], wx) : row_b[xa];
                v = lerp_argb(v, v2, wy);
            }
            if (v >> 24 == 0)
                continue; /* clear: what is under it stays */
            write_px(d, out, x0 + i, v >> 24 == 255 ? v & 0xFFFFFF : over(v, read_px(d, out, x0 + i)));
        }
    }
    free(cx);
    free(row_a);
    free(row_b);
    RET(Ok, 14);
}

static const ShimDef GDIPLUS[] = {
    { "gdiplus.dll", "GdiplusStartup", sh_GdiplusStartup },
    { "gdiplus.dll", "NotificationHook", sh_NotificationHook },
    { "gdiplus.dll", "NotificationUnhook", sh_NotificationUnhook },
    { "gdiplus.dll", "GdipAlloc", sh_GdipAlloc },
    { "gdiplus.dll", "GdipFree", sh_GdipFree },
    { "gdiplus.dll", "GdipCreateBitmapFromScan0", sh_GdipCreateBitmapFromScan0 },
    { "gdiplus.dll", "GdipCloneImage", sh_GdipCloneImage },
    { "gdiplus.dll", "GdipDisposeImage", sh_GdipDisposeImage },
    { "gdiplus.dll", "GdipGetImageGraphicsContext", sh_GdipGetImageGraphicsContext },
    { "gdiplus.dll", "GdipDeleteGraphics", sh_GdipDeleteGraphics },
    { "gdiplus.dll", "GdipSetInterpolationMode", sh_GdipSetInterpolationMode },
    { "gdiplus.dll", "GdipSetPixelOffsetMode", sh_GdipSetPixelOffsetMode },
    { "gdiplus.dll", "GdipDrawImageRectRectI", sh_GdipDrawImageRectRectI },
    { NULL, NULL, NULL },
};

void gdiplus_init(void) { thunk_register(GDIPLUS); }
