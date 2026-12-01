/* GDI32 in software (gdi.h): objects, device contexts, bitmaps and DIBs, blits with raster
 * operations, brushes, pens, lines and paths, regions and clipping, palettes, the gamma ramp - and
 * the USER32 functions that are GDI underneath (GetDC, BeginPaint, FillRect...). Text is in
 * gdi_text.c.
 *
 * Coordinates: MM_TEXT only (one logical unit a pixel), with the viewport origin applied. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gdi.h"
#include "gthread.h"
#include "gwin.h"
#include "thunk.h"
#include "user32.h"

#define GDI_BASE 0x00460000u
#define GDI_MAX 8192u

static GObj* g_objs; /* GDI_MAX of them */

GObj* gdi_obj(uint32_t h, GKind kind)
{
    if (h < GDI_BASE || (h - GDI_BASE) % 4)
        return NULL;
    uint32_t i = (h - GDI_BASE) / 4;
    if (i >= GDI_MAX || g_objs[i].kind == G_FREE || (kind && g_objs[i].kind != kind))
        return NULL;
    return &g_objs[i];
}

static uint32_t g_next_free;

uint32_t gdi_new_obj(GKind kind)
{
    for (uint32_t k = 0; k < GDI_MAX; ++k)
    {
        uint32_t i = (g_next_free + k) % GDI_MAX;
        if (i && g_objs[i].kind == G_FREE)
        {
            memset(&g_objs[i], 0, sizeof g_objs[i]);
            g_objs[i].kind = kind;
            g_next_free = i + 1;
            return GDI_BASE + 4 * i;
        }
    }
    rt_log("[gdi] out of GDI objects\n");
    return 0;
}

/* --- regions ------------------------------------------------------------------------------------ */
static void rgn_free(GRgn* r)
{
    free(r->r);
    memset(r, 0, sizeof *r);
}

static void rgn_add(GRgn* r, GRect x)
{
    if (x.l >= x.r || x.t >= x.b)
        return;
    if (r->n == r->cap)
    {
        r->cap = r->cap ? r->cap * 2 : 8;
        r->r = (GRect*)realloc(r->r, sizeof(GRect) * (size_t)r->cap);
    }
    r->r[r->n++] = x;
}

static void rgn_set_rect(GRgn* r, GRect x)
{
    r->n = 0;
    rgn_add(r, x);
}

static void rgn_copy(GRgn* dst, const GRgn* src)
{
    dst->n = 0;
    for (int i = 0; i < src->n; ++i)
        rgn_add(dst, src->r[i]);
}

static int rgn_contains(const GRgn* r, int32_t x, int32_t y)
{
    for (int i = 0; i < r->n; ++i)
        if (x >= r->r[i].l && x < r->r[i].r && y >= r->r[i].t && y < r->r[i].b)
            return 1;
    return 0;
}

static int cmp_i32(const void* a, const void* b)
{
    int32_t x = *(const int32_t*)a, y = *(const int32_t*)b;
    return x < y ? -1 : x > y;
}

/* Sorted distinct edges of both regions along one axis (0: x, 1: y). */
static int32_t* edges(const GRgn* a, const GRgn* b, int axis, int* n)
{
    int32_t* e = (int32_t*)malloc(sizeof(int32_t) * (size_t)(4 * (a->n + b->n) + 1));
    int k = 0;
    const GRgn* rs[2] = { a, b };
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < rs[j]->n; ++i)
        {
            e[k++] = axis ? rs[j]->r[i].t : rs[j]->r[i].l;
            e[k++] = axis ? rs[j]->r[i].b : rs[j]->r[i].r;
        }
    qsort(e, (size_t)k, sizeof *e, cmp_i32);
    int m = 0;
    for (int i = 0; i < k; ++i)
        if (!m || e[m - 1] != e[i])
            e[m++] = e[i];
    *n = m;
    return e;
}

/* RGN_AND 1, RGN_OR 2, RGN_XOR 3, RGN_DIFF 4, RGN_COPY 5: on a grid of both regions' edges, each
 * cell in or out, then cells joined along rows and rows of equal spans joined downwards. */
static void rgn_combine(GRgn* out, const GRgn* a, const GRgn* b, int mode)
{
    GRgn res = { 0 };
    if (mode == 5)
    {
        rgn_copy(&res, a);
    }
    else
    {
        int nx, ny;
        int32_t* xs = edges(a, b, 0, &nx);
        int32_t* ys = edges(a, b, 1, &ny);
        GRect* prev = NULL;
        int nprev = 0;
        for (int j = 0; j + 1 < ny; ++j)
        {
            GRect* row = (GRect*)malloc(sizeof(GRect) * (size_t)(nx + 1));
            int nrow = 0;
            int32_t cy = ys[j];
            for (int i = 0; i + 1 < nx; ++i)
            {
                int32_t cx = xs[i];
                int ia = rgn_contains(a, cx, cy), ib = rgn_contains(b, cx, cy);
                int in = mode == 1 ? ia && ib : mode == 2 ? ia || ib : mode == 3 ? ia != ib : ia && !ib;
                if (!in)
                    continue;
                if (nrow && row[nrow - 1].r == cx)
                    row[nrow - 1].r = xs[i + 1];
                else
                    row[nrow++] = (GRect){ cx, ys[j], xs[i + 1], ys[j + 1] };
            }
            /* a row with exactly the spans of the one above extends it */
            int same = prev && nprev == nrow;
            for (int k = 0; same && k < nrow; ++k)
                same = prev[k].l == row[k].l && prev[k].r == row[k].r && prev[k].b == row[k].t;
            if (same)
                for (int k = 0; k < nrow; ++k)
                    prev[k].b = row[k].b;
            else
            {
                for (int k = 0; k < nprev; ++k)
                    rgn_add(&res, prev[k]);
                free(prev);
                prev = row, nprev = nrow;
                row = NULL;
            }
            free(row);
        }
        for (int k = 0; k < nprev; ++k)
            rgn_add(&res, prev[k]);
        free(prev);
        free(xs);
        free(ys);
    }
    rgn_free(out);
    *out = res;
}

static GRect rgn_box(const GRgn* r)
{
    GRect b = { 0, 0, 0, 0 };
    for (int i = 0; i < r->n; ++i)
    {
        if (!i)
            b = r->r[0];
        else
        {
            if (r->r[i].l < b.l)
                b.l = r->r[i].l;
            if (r->r[i].t < b.t)
                b.t = r->r[i].t;
            if (r->r[i].r > b.r)
                b.r = r->r[i].r;
            if (r->r[i].b > b.b)
                b.b = r->r[i].b;
        }
    }
    return b;
}

static uint32_t rgn_type(const GRgn* r) { return r->n == 0 ? 1u : r->n == 1 ? 2u : 3u; } /* NULLREGION, SIMPLE, COMPLEX */

static GRect rd_rect(uint32_t a) { return (GRect){ (int32_t)rd32(a), (int32_t)rd32(a + 4), (int32_t)rd32(a + 8), (int32_t)rd32(a + 12) }; }
static void wr_rect(uint32_t a, GRect r)
{
    wr32(a, (uint32_t)r.l), wr32(a + 4, (uint32_t)r.t), wr32(a + 8, (uint32_t)r.r), wr32(a + 12, (uint32_t)r.b);
}

static GRect isect(GRect a, GRect b)
{
    GRect r = { a.l > b.l ? a.l : b.l, a.t > b.t ? a.t : b.t, a.r < b.r ? a.r : b.r, a.b < b.b ? a.b : b.b };
    if (r.l > r.r)
        r.r = r.l;
    if (r.t > r.b)
        r.b = r.t;
    return r;
}

/* --- pixels ------------------------------------------------------------------------------------- */
static inline unsigned char* row_ptr(const GBitmap* b, int32_t y)
{
    return GUEST_PTR(b->bits + (uint32_t)((b->bottom_up ? b->h - 1 - y : y) * b->stride));
}

static inline int mask_shift(uint32_t m)
{
    int s = 0;
    if (!m)
        return 0;
    while (!(m & 1))
        m >>= 1, s++;
    return s;
}

static inline int mask_bits(uint32_t m)
{
    int n = 0;
    m >>= mask_shift(m);
    while (m & 1)
        m >>= 1, n++;
    return n;
}

/* one component out of a packed pixel, widened to 8 bits */
static inline uint32_t unpack(uint32_t v, uint32_t m)
{
    if (!m)
        return 0;
    int s = mask_shift(m), n = mask_bits(m);
    uint32_t c = (v & m) >> s;
    if (n >= 8)
        return c >> (n - 8);
    /* n bits to 8 by repeating them: 5 bits abcde -> abcdeabc */
    uint32_t r = 0;
    for (int k = 8 - n; k > -n; k -= n)
        r |= k >= 0 ? c << k : c >> -k;
    return r & 0xFF;
}

static inline uint32_t pack(uint32_t c8, uint32_t m)
{
    if (!m)
        return 0;
    int s = mask_shift(m), n = mask_bits(m);
    uint32_t c = n >= 8 ? c8 << (n - 8) : c8 >> (8 - n);
    return (c << s) & m;
}

static int nearest_index(const GBitmap* b, uint32_t rgb)
{
    int best = 0;
    uint32_t bd = ~0u;
    for (int i = 0; i < b->npal; ++i)
    {
        int dr = (int)((b->pal[i] >> 16) & 0xFF) - (int)((rgb >> 16) & 0xFF);
        int dg = (int)((b->pal[i] >> 8) & 0xFF) - (int)((rgb >> 8) & 0xFF);
        int db = (int)(b->pal[i] & 0xFF) - (int)(rgb & 0xFF);
        uint32_t d = (uint32_t)(dr * dr * 3 + dg * dg * 4 + db * db * 2);
        if (d < bd)
            bd = d, best = i;
        if (!d)
            break;
    }
    return best;
}

/* a 16-bit pixel's color, by its masks (as gdi_get_rgb reads it) */
uint32_t gdi_rgb16(uint32_t v, const uint32_t* masks)
{
    return (unpack(v, masks[0]) << 16) | (unpack(v, masks[1]) << 8) | unpack(v, masks[2]);
}

uint32_t gdi_get_rgb(const GBitmap* b, int32_t x, int32_t y)
{
    const unsigned char* p = row_ptr(b, y);
    switch (b->bpp)
    {
    case 1: return b->pal[(p[x >> 3] >> (7 - (x & 7))) & 1];
    case 4: return b->pal[(p[x >> 1] >> ((x & 1) ? 0 : 4)) & 0xF];
    case 8: return b->pal[p[x]];
    case 16:
    {
        uint32_t v = (uint32_t)p[2 * x] | ((uint32_t)p[2 * x + 1] << 8);
        return (unpack(v, b->masks[0]) << 16) | (unpack(v, b->masks[1]) << 8) | unpack(v, b->masks[2]);
    }
    case 24: return ((uint32_t)p[3 * x + 2] << 16) | ((uint32_t)p[3 * x + 1] << 8) | p[3 * x];
    case 32:
    {
        uint32_t v;
        memcpy(&v, p + 4 * x, 4);
        if (b->masks[0] == 0xFF0000u && b->masks[1] == 0xFF00u && b->masks[2] == 0xFFu)
            return v & 0xFFFFFFu;
        return (unpack(v, b->masks[0]) << 16) | (unpack(v, b->masks[1]) << 8) | unpack(v, b->masks[2]);
    }
    default: return 0;
    }
}

void gdi_put_rgb(GBitmap* b, int32_t x, int32_t y, uint32_t rgb)
{
    unsigned char* p = row_ptr(b, y);
    switch (b->bpp)
    {
    case 1:
    {
        int i = nearest_index(b, rgb) & 1;
        unsigned char m = (unsigned char)(0x80 >> (x & 7));
        p[x >> 3] = (unsigned char)(i ? p[x >> 3] | m : p[x >> 3] & ~m);
        break;
    }
    case 4:
    {
        int i = nearest_index(b, rgb) & 0xF;
        p[x >> 1] = (unsigned char)((x & 1) ? (p[x >> 1] & 0xF0) | i : (p[x >> 1] & 0x0F) | (i << 4));
        break;
    }
    case 8: p[x] = (unsigned char)nearest_index(b, rgb); break;
    case 16:
    {
        uint32_t v = pack((rgb >> 16) & 0xFF, b->masks[0]) | pack((rgb >> 8) & 0xFF, b->masks[1]) | pack(rgb & 0xFF, b->masks[2]);
        p[2 * x] = (unsigned char)v, p[2 * x + 1] = (unsigned char)(v >> 8);
        break;
    }
    case 24: p[3 * x] = (unsigned char)rgb, p[3 * x + 1] = (unsigned char)(rgb >> 8), p[3 * x + 2] = (unsigned char)(rgb >> 16); break;
    case 32:
    {
        uint32_t v = (b->masks[0] == 0xFF0000u && b->masks[1] == 0xFF00u && b->masks[2] == 0xFFu)
            ? rgb
            : pack((rgb >> 16) & 0xFF, b->masks[0]) | pack((rgb >> 8) & 0xFF, b->masks[1]) | pack(rgb & 0xFF, b->masks[2]);
        memcpy(p + 4 * x, &v, 4);
        break;
    }
    }
}

static void default_masks(GBitmap* b)
{
    if (b->bpp == 16)
        b->masks[0] = 0x7C00, b->masks[1] = 0x03E0, b->masks[2] = 0x001F;
    else if (b->bpp == 32 || b->bpp == 24)
        b->masks[0] = 0xFF0000, b->masks[1] = 0xFF00, b->masks[2] = 0xFF;
}

static void mono_palette(GBitmap* b)
{
    b->pal[0] = 0x000000, b->pal[1] = 0xFFFFFF, b->npal = 2;
}

/* the system palette's 20 static colors, then grays: the color table of a new 8-bit bitmap */
static void default_palette(uint32_t* pal, int* n)
{
    static const uint32_t stat[20] = { 0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
                                       0xC0DCC0, 0xA6CAF0, 0xFFFBF0, 0xA0A0A4, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00,
                                       0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF };
    for (int i = 0; i < 256; ++i)
        pal[i] = (uint32_t)(i * 0x010101);
    for (int i = 0; i < 10; ++i)
        pal[i] = stat[i], pal[246 + i] = stat[10 + i];
    *n = 256;
}

/* --- bitmaps ------------------------------------------------------------------------------------ */
static int g_screen_bpp = 32;
void gdi_set_screen_bpp(int bpp) { g_screen_bpp = bpp; }
int gdi_screen_bpp(void) { return g_screen_bpp; }

/* a new bitmap object with storage of its own (zeroed), bottom-up as a DIB is unless top_down */
static uint32_t new_bitmap(int32_t w, int32_t h, int bpp, int dib, int bottom_up)
{
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768)
        return 0;
    uint32_t hb = gdi_new_obj(G_BITMAP);
    if (!hb)
        return 0;
    GBitmap* b = &gdi_obj(hb, G_BITMAP)->u.bmp;
    b->w = w, b->h = h, b->bpp = bpp, b->dib = dib, b->bottom_up = bottom_up;
    b->stride = ((w * bpp + 31) / 32) * 4;
    b->bits = gheap_alloc((uint32_t)(b->stride * h), 1);
    b->owned = 1;
    if (!b->bits)
    {
        gdi_obj(hb, G_BITMAP)->kind = G_FREE;
        return 0;
    }
    default_masks(b);
    if (bpp == 1)
        mono_palette(b);
    else if (bpp <= 8)
        default_palette(b->pal, &b->npal);
    return hb;
}

/* A BITMAPINFO in guest memory: size, format and color table into b (no storage). Returns 0 if it
 * is not one we can read. usage 1 (DIB_PAL_COLORS) takes the DC's palette indices. */
static int read_bmi(uint32_t bmi, GBitmap* b, uint32_t usage, GObj* dc)
{
    uint32_t hsize = rd32(bmi);
    int32_t w = (int32_t)rd32(bmi + 4), h = (int32_t)rd32(bmi + 8);
    int bpp = rd16(bmi + 14);
    uint32_t comp = rd32(bmi + 16), clr_used = hsize >= 40 ? rd32(bmi + 32) : 0;
    if (hsize < 40 || (comp != 0 && comp != 3) || !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32))
        return 0;
    memset(b, 0, sizeof *b);
    b->w = w, b->h = h < 0 ? -h : h, b->bottom_up = h > 0, b->bpp = bpp, b->dib = 1;
    b->stride = ((w * bpp + 31) / 32) * 4;
    default_masks(b);
    uint32_t after = bmi + hsize;
    if (comp == 3) /* BI_BITFIELDS: three masks after a 40-byte header (inside a V4/V5 one) */
    {
        uint32_t m = hsize >= 52 ? bmi + 40 : after;
        b->masks[0] = rd32(m), b->masks[1] = rd32(m + 4), b->masks[2] = rd32(m + 8);
        if (hsize < 52)
            after += 12;
    }
    if (bpp <= 8)
    {
        int n = clr_used ? (int)clr_used : 1 << bpp;
        if (n > 256)
            n = 256;
        b->npal = n;
        for (int i = 0; i < n; ++i)
        {
            if (usage == 1)
            {
                uint16_t idx = rd16(after + 2 * (uint32_t)i);
                GObj* p = dc ? gdi_obj(dc->u.dc.s.palette, G_PALETTE) : NULL;
                uint32_t e = p && idx < p->u.pal.n ? p->u.pal.entries[idx] : 0;
                b->pal[i] = ((e & 0xFF) << 16) | (e & 0xFF00) | ((e >> 16) & 0xFF);
            }
            else
                b->pal[i] = rd32(after + 4 * (uint32_t)i) & 0xFFFFFFu; /* RGBQUAD: B, G, R */
        }
    }
    return 1;
}

/* --- DCs ---------------------------------------------------------------------------------------- */
static uint32_t g_stock[20];
static uint32_t g_default_bitmap; /* a memory DC's 1 x 1 monochrome bitmap */

static void dc_defaults(GDCState* s)
{
    memset(s, 0, sizeof *s);
    s->brush = g_stock[0]; /* WHITE_BRUSH */
    s->pen = g_stock[7];   /* BLACK_PEN */
    s->font = g_stock[13]; /* SYSTEM_FONT */
    s->palette = g_stock[15];
    s->text_color = 0x000000, s->bk_color = 0xFFFFFF;
    s->bk_mode = 2, s->rop2 = 13, s->map_mode = 1;
}

static uint32_t new_dc(int memory, uint32_t hwnd)
{
    uint32_t h = gdi_new_obj(G_DC);
    if (!h)
        return 0;
    GObj* d = gdi_obj(h, G_DC);
    dc_defaults(&d->u.dc.s);
    d->u.dc.memory = memory;
    d->u.dc.hwnd = hwnd;
    d->u.dc.s.bitmap = memory ? g_default_bitmap : 0;
    return h;
}

/* Window backing bitmaps: what GetDC(hwnd) and BeginPaint draw into (0: the screen). */
typedef struct WinSurf
{
    uint32_t hwnd, bitmap;
} WinSurf;
static WinSurf g_wins[16];

GBitmap* gdi_window_bitmap(uint32_t hwnd)
{
    uint32_t w = 640, h = 480;
    if (hwnd)
        user32_client_size(hwnd, &w, &h);
    else
    {
        uint32_t hz;
        user32_desktop_mode(&w, &h, &hz);
    }
    if (!w || !h)
        w = 640, h = 480;
    for (int i = 0; i < 16; ++i)
        if (g_wins[i].bitmap && g_wins[i].hwnd == hwnd)
        {
            GObj* o = gdi_obj(g_wins[i].bitmap, G_BITMAP);
            if (o && o->u.bmp.w == (int32_t)w && o->u.bmp.h == (int32_t)h)
                return &o->u.bmp;
            if (o)
            {
                gheap_free(o->u.bmp.bits);
                o->kind = G_FREE;
            }
            g_wins[i].bitmap = 0;
        }
    for (int i = 0; i < 16; ++i)
        if (!g_wins[i].bitmap)
        {
            uint32_t hb = new_bitmap((int32_t)w, (int32_t)h, 32, 0, 0);
            if (!hb)
                return NULL;
            g_wins[i].hwnd = hwnd, g_wins[i].bitmap = hb;
            gdi_obj(hb, G_BITMAP)->stock = 1;
            return &gdi_obj(hb, G_BITMAP)->u.bmp;
        }
    return NULL;
}

GBitmap* gdi_dc_bitmap(GObj* dc)
{
    if (dc->u.dc.memory || dc->u.dc.s.bitmap)
    {
        GObj* b = gdi_obj(dc->u.dc.s.bitmap, G_BITMAP);
        return b ? &b->u.bmp : NULL;
    }
    return gdi_window_bitmap(dc->u.dc.hwnd);
}

int gdi_dc_clip(GObj* dc, GRect* out, int max)
{
    GBitmap* b = gdi_dc_bitmap(dc);
    if (!b)
        return 0;
    GRect full = { 0, 0, b->w, b->h };
    if (!dc->u.dc.s.has_clip)
    {
        out[0] = full;
        return max > 0;
    }
    int n = 0;
    for (int i = 0; i < dc->u.dc.s.clip.n && n < max; ++i)
    {
        GRect r = isect(dc->u.dc.s.clip.r[i], full);
        if (r.l < r.r && r.t < r.b)
            out[n++] = r;
    }
    return n;
}

#define MAX_CLIP 256

uint32_t gdi_dc_for_memory(uint32_t bits, int32_t w, int32_t h, int32_t stride, int bpp, const uint32_t masks[3],
    const uint32_t* pal, int npal)
{
    uint32_t hb = gdi_new_obj(G_BITMAP);
    if (!hb)
        return 0;
    GBitmap* b = &gdi_obj(hb, G_BITMAP)->u.bmp;
    b->bits = bits, b->w = w, b->h = h, b->stride = stride, b->bpp = bpp, b->dib = 1;
    default_masks(b);
    if (masks && masks[0])
        memcpy(b->masks, masks, sizeof b->masks);
    if (pal && npal)
    {
        memcpy(b->pal, pal, sizeof(uint32_t) * (size_t)(npal > 256 ? 256 : npal));
        b->npal = npal > 256 ? 256 : npal;
    }
    else if (bpp <= 8)
        default_palette(b->pal, &b->npal);
    uint32_t hdc = new_dc(1, 0);
    if (!hdc)
        return 0;
    gdi_obj(hdc, G_DC)->u.dc.s.bitmap = hb;
    b->selected_in = hdc;
    return hdc;
}

static void dc_free(GObj* d)
{
    rgn_free(&d->u.dc.s.clip);
    for (int i = 0; i < d->u.dc.nsaved; ++i)
        rgn_free(&d->u.dc.saved[i].clip);
    free(d->u.dc.path);
    GObj* b = gdi_obj(d->u.dc.s.bitmap, G_BITMAP);
    if (b && b->u.bmp.selected_in == (uint32_t)(d - g_objs) * 4 + GDI_BASE)
        b->u.bmp.selected_in = 0;
    d->kind = G_FREE;
}

void gdi_release_memory_dc(uint32_t hdc)
{
    GObj* d = gdi_obj(hdc, G_DC);
    if (!d)
        return;
    GObj* b = gdi_obj(d->u.dc.s.bitmap, G_BITMAP);
    if (b && !b->u.bmp.owned)
        b->kind = G_FREE; /* the wrapper over the surface's memory */
    dc_free(d);
}

/* --- brushes and fills -------------------------------------------------------------------------- */
/* The color a brush paints at device (x, y); 0 when it is the null brush (*none set). */
static uint32_t brush_rgb(GObj* dc, uint32_t hbrush, int32_t x, int32_t y, int* none)
{
    GObj* br = gdi_obj(hbrush, G_BRUSH);
    *none = 0;
    if (!br || br->u.brush.style == 1)
    {
        *none = 1;
        return 0;
    }
    if (br->u.brush.style == 3)
    {
        GObj* pb = gdi_obj(br->u.brush.pattern, G_BITMAP);
        if (pb && pb->u.bmp.w > 0 && pb->u.bmp.h > 0)
        {
            const GBitmap* p = &pb->u.bmp;
            int32_t px = ((x % p->w) + p->w) % p->w, py = ((y % p->h) + p->h) % p->h;
            if (p->bpp == 1 && !p->dib) /* monochrome: 0 the text color, 1 the background */
            {
                const unsigned char* r = row_ptr(p, py);
                int bit = (r[px >> 3] >> (7 - (px & 7))) & 1;
                return gdi_cr_to_rgb(bit ? dc->u.dc.s.bk_color : dc->u.dc.s.text_color);
            }
            return gdi_get_rgb(p, px, py);
        }
    }
    return gdi_cr_to_rgb(br->u.brush.color);
}

/* the ternary raster operation on 24-bit values: bit i of the code is the result for
 * (P << 2) | (S << 1) | D */
static inline uint32_t rop3(uint8_t code, uint32_t p, uint32_t s, uint32_t d)
{
    uint32_t r = 0;
    for (int i = 0; i < 8; ++i)
        if (code & (1u << i))
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? s : ~s) & ((i & 1) ? d : ~d);
    return r & 0xFFFFFFu;
}

/* Fills a device rectangle with the DC's brush (or the given one), through the clip. */
static void fill_device_rect(GObj* dc, GRect r, uint32_t hbrush, uint8_t code)
{
    GBitmap* b = gdi_dc_bitmap(dc);
    if (!b)
        return;
    GRect clip[MAX_CLIP];
    int nc = gdi_dc_clip(dc, clip, MAX_CLIP);
    for (int c = 0; c < nc; ++c)
    {
        GRect x = isect(r, clip[c]);
        for (int32_t yy = x.t; yy < x.b; ++yy)
            for (int32_t xx = x.l; xx < x.r; ++xx)
            {
                int none;
                uint32_t p = brush_rgb(dc, hbrush, xx, yy, &none);
                if (none && code == 0xF0)
                    continue;
                uint32_t v = code == 0xF0 ? p : rop3(code, p, 0, gdi_get_rgb(b, xx, yy));
                gdi_put_rgb(b, xx, yy, v);
            }
    }
}

/* --- blits -------------------------------------------------------------------------------------- */
static int64_t g_blit_key = -1; /* TransparentBlt: the source color (0x00RRGGBB) not copied */

/* src (a bitmap, or NULL for a pattern-only operation) to the DC's bitmap: dest rectangle in device
 * coordinates, source rectangle in the source's pixels, stretched nearest-neighbour when the sizes
 * differ (negative sizes mirror). A monochrome source becomes the destination DC's text and
 * background colors. */
static void blit(GObj* dc, int32_t dx, int32_t dy, int32_t dw, int32_t dh, const GBitmap* src, int32_t sx, int32_t sy,
    int32_t sw, int32_t sh, uint32_t rop)
{
    GBitmap* b = gdi_dc_bitmap(dc);
    if (!b || !dw || !dh)
        return;
    uint8_t code = (uint8_t)(rop >> 16);
    int mirror_x = (dw < 0) != (sw < 0), mirror_y = (dh < 0) != (sh < 0);
    if (dw < 0)
        dx += dw, dw = -dw;
    if (dh < 0)
        dy += dh, dh = -dh;
    if (sw < 0)
        sx += sw, sw = -sw;
    if (sh < 0)
        sy += sh, sh = -sh;
    int uses_src = ((code >> 2) & 0x33) != (code & 0x33);
    if (uses_src && (!src || !sw || !sh))
        return;
    int uses_dst = ((code >> 1) & 0x55) != (code & 0x55);
    int mono_src = src && src->bpp == 1 && !src->dib;
    uint32_t fg = gdi_cr_to_rgb(dc->u.dc.s.text_color), bg = gdi_cr_to_rgb(dc->u.dc.s.bk_color);
    GRect clip[MAX_CLIP];
    int nc = gdi_dc_clip(dc, clip, MAX_CLIP);
    GRect dr = { dx, dy, dx + dw, dy + dh };
    int same_size = sw == dw && sh == dh && !mirror_x && !mirror_y;
    for (int c = 0; c < nc; ++c)
    {
        GRect x = isect(dr, clip[c]);
        if (x.l >= x.r || x.t >= x.b)
            continue;
        /* the common case: a plain copy between bitmaps of one format, row by row */
        if (code == 0xCC && same_size && g_blit_key < 0 && src && src->bpp == b->bpp && b->bpp >= 8 && !mono_src &&
            (b->bpp > 8 || !memcmp(src->pal, b->pal, sizeof(uint32_t) * (size_t)b->npal)) &&
            (b->bpp == 8 || b->bpp == 24 || !memcmp(src->masks, b->masks, sizeof b->masks)))
        {
            int32_t ox = x.l - dx, oy = x.t - dy;
            if (sx + ox < 0 || sy + oy < 0)
                goto slow;
            int32_t w = x.r - x.l, bpp8 = b->bpp / 8;
            if (sx + ox + w > src->w)
                w = src->w - (sx + ox);
            for (int32_t yy = x.t; yy < x.b && sy + oy + (yy - x.t) < src->h; ++yy)
                if (w > 0)
                    memmove(row_ptr(b, yy) + x.l * bpp8, row_ptr(src, sy + oy + (yy - x.t)) + (sx + ox) * bpp8,
                        (size_t)(w * bpp8));
            continue;
        }
    slow:
        for (int32_t yy = x.t; yy < x.b; ++yy)
        {
            int32_t ry = (yy - dy);
            int32_t syy = sy + (mirror_y ? (dh - 1 - ry) : ry) * sh / dh;
            for (int32_t xx = x.l; xx < x.r; ++xx)
            {
                uint32_t s = 0;
                if (uses_src)
                {
                    int32_t rx = (xx - dx);
                    int32_t sxx = sx + (mirror_x ? (dw - 1 - rx) : rx) * sw / dw;
                    if (sxx < 0 || syy < 0 || sxx >= src->w || syy >= src->h)
                        continue;
                    if (mono_src)
                    {
                        const unsigned char* r = row_ptr(src, syy);
                        s = ((r[sxx >> 3] >> (7 - (sxx & 7))) & 1) ? bg : fg;
                    }
                    else
                        s = gdi_get_rgb(src, sxx, syy);
                    if (g_blit_key >= 0 && s == (uint32_t)g_blit_key)
                        continue;
                }
                if (code == 0xCC)
                {
                    gdi_put_rgb(b, xx, yy, s);
                    continue;
                }
                int none = 0;
                uint32_t p = brush_rgb(dc, dc->u.dc.s.brush, xx, yy, &none);
                uint32_t d = uses_dst ? gdi_get_rgb(b, xx, yy) : 0;
                gdi_put_rgb(b, xx, yy, rop3(code, p, s, d));
            }
        }
    }
}

/* --- the shims: objects ------------------------------------------------------------------------- */
static void sh_GetStockObject(Guest* g)
{
    uint32_t i = ARG(0);
    RET(i < 20 ? g_stock[i] : 0, 1);
}

static void sh_GetObjectType(Guest* g)
{
    GObj* o = gdi_obj(ARG(0), 0);
    if (!o)
        RET(0, 1);
    if (o->kind == G_DC && o->u.dc.memory)
        RET(10, 1); /* OBJ_MEMDC */
    RET((uint32_t)o->kind, 1);
}

static void sh_DeleteObject(Guest* g)
{
    GObj* o = gdi_obj(ARG(0), 0);
    if (!o)
        RET(0, 1);
    if (o->stock)
        RET(1, 1);
    switch (o->kind)
    {
    case G_BITMAP:
        if (o->u.bmp.selected_in)
            RET(0, 1); /* still selected: Windows refuses */
        if (o->u.bmp.owned)
            gheap_free(o->u.bmp.bits);
        break;
    case G_REGION: rgn_free(&o->u.rgn); break;
    case G_FONT: gdi_font_destroy(o->u.font); break;
    case G_DC: RET(0, 1);
    default: break;
    }
    o->kind = G_FREE;
    RET(1, 1);
}

/* GetObjectA(h, size, buf): BITMAP / DIBSECTION, LOGPEN, LOGBRUSH, or a palette's entry count */
static void sh_GetObjectA(Guest* g)
{
    GObj* o = gdi_obj(ARG(0), 0);
    uint32_t n = ARG(1), buf = ARG(2);
    if (!o)
        RET(0, 3);
    switch (o->kind)
    {
    case G_BITMAP:
    {
        const GBitmap* b = &o->u.bmp;
        uint32_t need = b->dib && n >= 84 ? 84 : 24;
        if (!buf)
            RET(need, 3);
        if (n < 24)
            RET(0, 3);
        wr32(buf, 0), wr32(buf + 4, (uint32_t)b->w), wr32(buf + 8, (uint32_t)b->h), wr32(buf + 12, (uint32_t)b->stride);
        wr16(buf + 16, 1), wr16(buf + 18, (uint16_t)b->bpp), wr32(buf + 20, b->dib ? b->bits : 0);
        if (need == 84) /* DIBSECTION: the BITMAPINFOHEADER, masks, section */
        {
            memset(GUEST_PTR(buf + 24), 0, 60);
            wr32(buf + 24, 40), wr32(buf + 28, (uint32_t)b->w), wr32(buf + 32, (uint32_t)(b->bottom_up ? b->h : -b->h));
            wr16(buf + 36, 1), wr16(buf + 38, (uint16_t)b->bpp), wr32(buf + 40, (b->bpp == 16 || b->bpp == 32) ? 3u : 0u);
            wr32(buf + 44, (uint32_t)(b->stride * b->h));
            wr32(buf + 64, b->masks[0]), wr32(buf + 68, b->masks[1]), wr32(buf + 72, b->masks[2]);
        }
        RET(need, 3);
    }
    case G_PEN:
        if (buf && n >= 16)
        {
            wr32(buf, (uint32_t)o->u.pen.style), wr32(buf + 4, (uint32_t)o->u.pen.width), wr32(buf + 8, 0);
            wr32(buf + 12, o->u.pen.color);
        }
        RET(16, 3);
    case G_BRUSH:
        if (buf && n >= 12)
            wr32(buf, (uint32_t)o->u.brush.style), wr32(buf + 4, o->u.brush.color), wr32(buf + 8, 0);
        RET(12, 3);
    case G_PALETTE:
        if (buf && n >= 2)
            wr16(buf, (uint16_t)o->u.pal.n);
        RET(2, 3);
    default: RET(0, 3);
    }
}

static void sh_CreateSolidBrush(Guest* g)
{
    uint32_t h = gdi_new_obj(G_BRUSH);
    if (h)
        gdi_obj(h, G_BRUSH)->u.brush.color = ARG(0) & 0xFFFFFFu;
    RET(h, 1);
}

static void sh_CreatePatternBrush(Guest* g)
{
    uint32_t h = gdi_new_obj(G_BRUSH);
    if (h)
    {
        GObj* b = gdi_obj(h, G_BRUSH);
        b->u.brush.style = 3, b->u.brush.pattern = ARG(0);
    }
    RET(h, 1);
}

/* CreatePen(style, width, color) */
static void sh_CreatePen(Guest* g)
{
    uint32_t h = gdi_new_obj(G_PEN);
    if (h)
    {
        GObj* p = gdi_obj(h, G_PEN);
        p->u.pen.style = (int)(ARG(0) & 0xF), p->u.pen.width = (int)ARG(1) < 1 ? 1 : (int)ARG(1), p->u.pen.color = ARG(2) & 0xFFFFFFu;
    }
    RET(h, 3);
}

/* CreateBitmap(w, h, planes, bpp, bits): a device-dependent bitmap; rows in bits are WORD-aligned */
static void sh_CreateBitmap(Guest* g)
{
    int32_t w = (int32_t)ARG(0), h = (int32_t)ARG(1);
    int bpp = (int)(ARG(2) * ARG(3));
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        RET(0, 5);
    uint32_t hb = new_bitmap(w, h, bpp, 0, 0);
    if (hb && ARG(4))
    {
        GBitmap* b = &gdi_obj(hb, G_BITMAP)->u.bmp;
        int32_t src_stride = ((w * bpp + 15) / 16) * 2;
        for (int32_t y = 0; y < h; ++y)
            memcpy(row_ptr(b, y), GUEST_PTR(ARG(4) + (uint32_t)(y * src_stride)), (size_t)src_stride);
    }
    RET(hb, 5);
}

/* CreateCompatibleBitmap(hdc, w, h): the format of the DC's bitmap (a memory DC's default one is
 * monochrome), else the screen's */
static void sh_CreateCompatibleBitmap(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap* cur = d ? gdi_dc_bitmap(d) : NULL;
    int bpp = cur ? cur->bpp : g_screen_bpp;
    if (bpp == 24)
        bpp = 32;
    uint32_t hb = new_bitmap((int32_t)ARG(1), (int32_t)ARG(2), bpp, 0, 0);
    if (hb && cur && bpp == cur->bpp)
    {
        GBitmap* b = &gdi_obj(hb, G_BITMAP)->u.bmp;
        memcpy(b->masks, cur->masks, sizeof b->masks);
        if (bpp <= 8 && bpp > 1)
            memcpy(b->pal, cur->pal, sizeof b->pal), b->npal = cur->npal;
    }
    RET(hb, 3);
}

/* CreateDIBSection(hdc, bmi, usage, &bits, section, offset) */
static void sh_CreateDIBSection(Guest* g)
{
    GBitmap info;
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!read_bmi(ARG(1), &info, ARG(2), d))
    {
        rt_log("[gdi] CreateDIBSection: a format not supported (bpp %u, compression %u)\n", rd16(ARG(1) + 14), rd32(ARG(1) + 16));
        RET(0, 6);
    }
    uint32_t hb = new_bitmap(info.w, info.h, info.bpp, 1, info.bottom_up);
    if (!hb)
        RET(0, 6);
    GBitmap* b = &gdi_obj(hb, G_BITMAP)->u.bmp;
    memcpy(b->masks, info.masks, sizeof b->masks);
    if (info.bpp <= 8)
        memcpy(b->pal, info.pal, sizeof b->pal), b->npal = info.npal;
    if (ARG(3))
        wr32(ARG(3), b->bits);
    RET(hb, 6);
}

static void sh_CreateCompatibleDC(Guest* g) { RET(new_dc(1, 0), 1); }

static void sh_DeleteDC(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 1);
    dc_free(d);
    RET(1, 1);
}

static uint32_t select_clip(GObj* d, GObj* r, int mode);

/* SelectObject(hdc, h): the previous object of that kind */
static void sh_SelectObject(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    uint32_t h = ARG(1);
    GObj* o = gdi_obj(h, 0);
    if (!d || !o)
        RET(0, 2);
    GDCState* s = &d->u.dc.s;
    uint32_t old = 0;
    switch (o->kind)
    {
    case G_BITMAP:
    {
        if (!d->u.dc.memory)
            RET(0, 2);
        old = s->bitmap;
        GObj* ob = gdi_obj(old, G_BITMAP);
        if (ob && ob->u.bmp.selected_in == ARG(0))
            ob->u.bmp.selected_in = 0;
        s->bitmap = h;
        o->u.bmp.selected_in = ARG(0);
        s->has_clip = 0; /* a new bitmap resets the clip to its whole area */
        break;
    }
    case G_BRUSH: old = s->brush, s->brush = h; break;
    case G_PEN: old = s->pen, s->pen = h; break;
    case G_FONT: old = s->font, s->font = h; break;
    case G_REGION: RET(select_clip(d, o, 5), 2);
    default: RET(0, 2);
    }
    RET(old, 2);
}

/* GetCurrentObject(hdc, type) */
static void sh_GetCurrentObject(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 2);
    switch (ARG(1))
    {
    case 1: RET(d->u.dc.s.pen, 2);
    case 2: RET(d->u.dc.s.brush, 2);
    case 5: RET(d->u.dc.s.palette, 2);
    case 6: RET(d->u.dc.s.font, 2);
    case 7: RET(d->u.dc.s.bitmap, 2);
    default: RET(0, 2);
    }
}

static void sh_SaveDC(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || d->u.dc.nsaved >= 16)
        RET(0, 1);
    GDCState* t = &d->u.dc.saved[d->u.dc.nsaved++];
    *t = d->u.dc.s;
    memset(&t->clip, 0, sizeof t->clip);
    rgn_copy(&t->clip, &d->u.dc.s.clip);
    RET((uint32_t)d->u.dc.nsaved, 1);
}

/* RestoreDC(hdc, n): n > 0 the state SaveDC numbered n, n < 0 relative to the latest */
static void sh_RestoreDC(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    int32_t n = (int32_t)ARG(1);
    if (!d)
        RET(0, 2);
    int target = n < 0 ? d->u.dc.nsaved + n : n - 1;
    if (target < 0 || target >= d->u.dc.nsaved)
        RET(0, 2);
    rgn_free(&d->u.dc.s.clip);
    d->u.dc.s = d->u.dc.saved[target];
    for (int i = target + 1; i < d->u.dc.nsaved; ++i)
        rgn_free(&d->u.dc.saved[i].clip);
    d->u.dc.nsaved = target;
    RET(1, 2);
}

static void sh_GdiFlush(Guest* g) { RET(1, 0); }

#define DC_SET(fn, field, nargs_)                       \
    static void fn(Guest* g)                            \
    {                                                   \
        GObj* d = gdi_obj(ARG(0), G_DC);                \
        if (!d)                                         \
            RET(0, nargs_);                             \
        uint32_t old = (uint32_t)d->u.dc.s.field;       \
        d->u.dc.s.field = ARG(1);                       \
        RET(old, nargs_);                               \
    }
DC_SET(sh_SetTextColor, text_color, 2)
DC_SET(sh_SetBkColor, bk_color, 2)
DC_SET(sh_SetBkMode, bk_mode, 2)
DC_SET(sh_SetROP2, rop2, 2)
DC_SET(sh_SetTextAlign, text_align, 2)
DC_SET(sh_SetMapMode, map_mode, 2)

static void sh_GetTextColor(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    RET(d ? d->u.dc.s.text_color : 0xFFFFFFFFu, 1);
}
static void sh_GetBkColor(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    RET(d ? d->u.dc.s.bk_color : 0xFFFFFFFFu, 1);
}
static void sh_GetMapMode(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    RET(d ? (uint32_t)d->u.dc.s.map_mode : 0, 1);
}

/* SetViewportOrgEx(hdc, x, y, &old) */
static void sh_SetViewportOrgEx(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 4);
    if (ARG(3))
        wr32(ARG(3), (uint32_t)d->u.dc.s.vp_x), wr32(ARG(3) + 4, (uint32_t)d->u.dc.s.vp_y);
    d->u.dc.s.vp_x = (int32_t)ARG(1), d->u.dc.s.vp_y = (int32_t)ARG(2);
    RET(1, 4);
}

/* DPtoLP / LPtoDP(hdc, points, n) */
static void map_points(Guest* g, int to_device)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 3);
    int32_t sx = to_device ? d->u.dc.s.vp_x : -d->u.dc.s.vp_x, sy = to_device ? d->u.dc.s.vp_y : -d->u.dc.s.vp_y;
    for (uint32_t i = 0; i < ARG(2); ++i)
    {
        uint32_t p = ARG(1) + 8 * i;
        wr32(p, rd32(p) + (uint32_t)sx), wr32(p + 4, rd32(p + 4) + (uint32_t)sy);
    }
    RET(1, 3);
}
static void sh_DPtoLP(Guest* g) { map_points(g, 0); }
static void sh_LPtoDP(Guest* g) { map_points(g, 1); }

/* GetDeviceCaps(hdc, index) */
static void sh_GetDeviceCaps(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap* b = d ? gdi_dc_bitmap(d) : NULL;
    int bpp = b && d->u.dc.memory ? b->bpp : g_screen_bpp;
    uint32_t w = 640, h = 480, hz = 60;
    user32_desktop_mode(&w, &h, &hz);
    switch (ARG(1))
    {
    case 2: RET(1, 2);                       /* TECHNOLOGY: DT_RASDISPLAY */
    case 4: RET(w * 254 / 960, 2);           /* HORZSIZE, mm */
    case 6: RET(h * 254 / 960, 2);           /* VERTSIZE */
    case 8: RET(b && d->u.dc.memory ? (uint32_t)b->w : w, 2);  /* HORZRES */
    case 10: RET(b && d->u.dc.memory ? (uint32_t)b->h : h, 2); /* VERTRES */
    case 12: RET((uint32_t)bpp, 2);          /* BITSPIXEL */
    case 14: RET(1, 2);                      /* PLANES */
    case 24: RET(bpp <= 8 ? 20u : 0xFFFFFFFFu, 2); /* NUMCOLORS */
    case 38: RET(0x1u | 0x8u | 0x80u | 0x200u | 0x800u | 0x2000u | (bpp <= 8 ? 0x100u : 0), 2); /* RASTERCAPS */
    case 88:
    case 90: RET(96, 2);                     /* LOGPIXELSX / Y */
    case 104: RET(bpp <= 8 ? 256u : 0, 2);   /* SIZEPALETTE */
    case 106: RET(bpp <= 8 ? 20u : 0, 2);    /* NUMRESERVED */
    case 108: RET(bpp <= 8 ? 18u : 24u, 2);  /* COLORRES */
    case 116: RET(hz, 2);                    /* VREFRESH */
    default: RET(0, 2);
    }
}

/* --- palettes ----------------------------------------------------------------------------------- */
/* CreatePalette(LOGPALETTE*): version, count, then PALETTEENTRY (R, G, B, flags) */
static void sh_CreatePalette(Guest* g)
{
    uint32_t h = gdi_new_obj(G_PALETTE);
    if (!h)
        RET(0, 1);
    GObj* p = gdi_obj(h, G_PALETTE);
    int n = rd16(ARG(0) + 2);
    p->u.pal.n = n > 256 ? 256 : n;
    for (int i = 0; i < p->u.pal.n; ++i)
        p->u.pal.entries[i] = rd32(ARG(0) + 4 + 4 * (uint32_t)i);
    RET(h, 1);
}

/* SetPaletteEntries(hpal, start, n, entries) */
static void sh_SetPaletteEntries(Guest* g)
{
    GObj* p = gdi_obj(ARG(0), G_PALETTE);
    if (!p)
        RET(0, 4);
    uint32_t done = 0;
    for (uint32_t i = 0; i < ARG(2) && ARG(1) + i < 256; ++i, ++done)
    {
        p->u.pal.entries[ARG(1) + i] = rd32(ARG(3) + 4 * i);
        if ((int)(ARG(1) + i) >= p->u.pal.n)
            p->u.pal.n = (int)(ARG(1) + i + 1);
    }
    RET(done, 4);
}

/* SelectPalette(hdc, hpal, background) */
static void sh_SelectPalette(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || !gdi_obj(ARG(1), G_PALETTE))
        RET(0, 3);
    uint32_t old = d->u.dc.s.palette;
    d->u.dc.s.palette = ARG(1);
    RET(old, 3);
}

static void sh_RealizePalette(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* p = d ? gdi_obj(d->u.dc.s.palette, G_PALETTE) : NULL;
    RET(p ? (uint32_t)p->u.pal.n : 0, 1);
}

/* SetDIBColorTable / GetDIBColorTable(hdc, start, n, RGBQUAD*): the selected DIB section's */
static void sh_SetDIBColorTable(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap* b = d ? gdi_dc_bitmap(d) : NULL;
    if (!b || b->bpp > 8)
        RET(0, 4);
    uint32_t done = 0;
    for (uint32_t i = 0; i < ARG(2) && ARG(1) + i < (1u << b->bpp); ++i, ++done)
        b->pal[ARG(1) + i] = rd32(ARG(3) + 4 * i) & 0xFFFFFFu;
    if ((int)(ARG(1) + done) > b->npal)
        b->npal = (int)(ARG(1) + done);
    RET(done, 4);
}

static void sh_GetDIBColorTable(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap* b = d ? gdi_dc_bitmap(d) : NULL;
    if (!b || b->bpp > 8)
        RET(0, 4);
    uint32_t done = 0;
    for (uint32_t i = 0; i < ARG(2) && (int)(ARG(1) + i) < b->npal; ++i, ++done)
        wr32(ARG(3) + 4 * i, b->pal[ARG(1) + i]);
    RET(done, 4);
}

/* --- the gamma ramp ----------------------------------------------------------------------------- */
static uint16_t g_ramp[3 * 256];
static int g_ramp_set;

const uint16_t* gdi_gamma_ramp(void) { return g_ramp_set ? g_ramp : NULL; }

static void sh_SetDeviceGammaRamp(Guest* g)
{
    int identity = 1;
    for (int i = 0; i < 3 * 256; ++i)
    {
        g_ramp[i] = rd16(ARG(1) + 2 * (uint32_t)i);
        identity &= (g_ramp[i] >> 8) == (i & 0xFF);
    }
    g_ramp_set = !identity;
    RET(1, 2);
}

static void sh_GetDeviceGammaRamp(Guest* g)
{
    for (int i = 0; i < 3 * 256; ++i)
        wr16(ARG(1) + 2 * (uint32_t)i, g_ramp_set ? g_ramp[i] : (uint16_t)((i & 0xFF) * 0x101));
    RET(1, 2);
}

/* --- pixels and blits --------------------------------------------------------------------------- */
static int dev_point(GObj* d, int32_t x, int32_t y, int32_t* dx, int32_t* dy)
{
    *dx = x + d->u.dc.s.vp_x, *dy = y + d->u.dc.s.vp_y;
    GRect clip[MAX_CLIP];
    int nc = gdi_dc_clip(d, clip, MAX_CLIP);
    for (int i = 0; i < nc; ++i)
        if (*dx >= clip[i].l && *dx < clip[i].r && *dy >= clip[i].t && *dy < clip[i].b)
            return 1;
    return 0;
}

static void sh_GetPixel(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    int32_t x, y;
    GBitmap* b = d ? gdi_dc_bitmap(d) : NULL;
    if (!b || !dev_point(d, (int32_t)ARG(1), (int32_t)ARG(2), &x, &y))
        RET(0xFFFFFFFFu, 3); /* CLR_INVALID */
    RET(gdi_rgb_to_cr(gdi_get_rgb(b, x, y)), 3);
}

static void set_pixel(Guest* g, int v)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    int32_t x, y;
    GBitmap* b = d ? gdi_dc_bitmap(d) : NULL;
    if (!b || !dev_point(d, (int32_t)ARG(1), (int32_t)ARG(2), &x, &y))
        RET(v ? 0u : 0xFFFFFFFFu, 4);
    gdi_put_rgb(b, x, y, gdi_cr_to_rgb(ARG(3)));
    RET(v ? 1u : gdi_rgb_to_cr(gdi_get_rgb(b, x, y)), 4);
}
static void sh_SetPixel(Guest* g) { set_pixel(g, 0); }
static void sh_SetPixelV(Guest* g) { set_pixel(g, 1); }

/* BitBlt(dst, x, y, w, h, src, sx, sy, rop) */
static void sh_BitBlt(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* s = gdi_obj(ARG(5), G_DC);
    if (!d)
        RET(0, 9);
    GBitmap* sb = s ? gdi_dc_bitmap(s) : NULL;
    int32_t sx = (int32_t)ARG(6) + (s ? s->u.dc.s.vp_x : 0), sy = (int32_t)ARG(7) + (s ? s->u.dc.s.vp_y : 0);
    blit(d, (int32_t)ARG(1) + d->u.dc.s.vp_x, (int32_t)ARG(2) + d->u.dc.s.vp_y, (int32_t)ARG(3), (int32_t)ARG(4), sb, sx, sy,
        (int32_t)ARG(3), (int32_t)ARG(4), ARG(8));
    RET(1, 9);
}

/* StretchBlt(dst, x, y, w, h, src, sx, sy, sw, sh, rop) */
static void sh_StretchBlt(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* s = gdi_obj(ARG(5), G_DC);
    if (!d)
        RET(0, 11);
    GBitmap* sb = s ? gdi_dc_bitmap(s) : NULL;
    int32_t sx = (int32_t)ARG(6) + (s ? s->u.dc.s.vp_x : 0), sy = (int32_t)ARG(7) + (s ? s->u.dc.s.vp_y : 0);
    blit(d, (int32_t)ARG(1) + d->u.dc.s.vp_x, (int32_t)ARG(2) + d->u.dc.s.vp_y, (int32_t)ARG(3), (int32_t)ARG(4), sb, sx, sy,
        (int32_t)ARG(8), (int32_t)ARG(9), ARG(10));
    RET(1, 11);
}

/* TransparentBlt(dst, x, y, w, h, src, sx, sy, sw, sh, transparent color): msimg32's */
static void sh_TransparentBlt(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* s = gdi_obj(ARG(5), G_DC);
    if (!d || !s)
        RET(0, 11);
    GBitmap* sb = gdi_dc_bitmap(s);
    g_blit_key = gdi_cr_to_rgb(ARG(10) & 0xFFFFFFu);
    blit(d, (int32_t)ARG(1) + d->u.dc.s.vp_x, (int32_t)ARG(2) + d->u.dc.s.vp_y, (int32_t)ARG(3), (int32_t)ARG(4), sb,
        (int32_t)ARG(6) + s->u.dc.s.vp_x, (int32_t)ARG(7) + s->u.dc.s.vp_y, (int32_t)ARG(8), (int32_t)ARG(9), 0xCC0020u);
    g_blit_key = -1;
    RET(1, 11);
}

/* StretchDIBits(hdc, x, y, w, h, sx, sy, sw, sh, bits, bmi, usage, rop): sy counts from the bottom
 * of a bottom-up DIB */
static void sh_StretchDIBits(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap src;
    if (!d || !read_bmi(ARG(10), &src, ARG(11), d))
        RET(0, 13);
    src.bits = ARG(9);
    int32_t sy = (int32_t)ARG(6), sh = (int32_t)ARG(8);
    if (src.bottom_up)
        sy = src.h - sy - sh;
    blit(d, (int32_t)ARG(1) + d->u.dc.s.vp_x, (int32_t)ARG(2) + d->u.dc.s.vp_y, (int32_t)ARG(3), (int32_t)ARG(4), &src,
        (int32_t)ARG(5), sy, (int32_t)ARG(7), sh, ARG(12));
    RET((uint32_t)sh, 13);
}

/* SetDIBitsToDevice(hdc, x, y, w, h, sx, sy, start_scan, lines, bits, bmi, usage) */
static void sh_SetDIBitsToDevice(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GBitmap src;
    if (!d || !read_bmi(ARG(10), &src, ARG(11), d))
        RET(0, 12);
    src.bits = ARG(9);
    int32_t h = (int32_t)ARG(4), sy = (int32_t)ARG(6);
    uint32_t start = ARG(7), lines = ARG(8);
    if (start || (int32_t)lines < src.h)
    {
        /* bands: the bits hold scan lines [start, start + lines) of the whole DIB (bottom-up: from the bottom) */
        src.h = (int32_t)lines;
        sy -= (int32_t)start;
    }
    if (src.bottom_up)
        sy = src.h - sy - h;
    blit(d, (int32_t)ARG(1) + d->u.dc.s.vp_x, (int32_t)ARG(2) + d->u.dc.s.vp_y, (int32_t)ARG(3), h, &src, (int32_t)ARG(5), sy,
        (int32_t)ARG(3), h, 0xCC0020u);
    RET(lines, 12);
}

/* GetDIBits(hdc, hbm, start, lines, bits, bmi, usage): the header filled in when bits is NULL */
static void sh_GetDIBits(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* ob = gdi_obj(ARG(1), G_BITMAP);
    uint32_t bmi = ARG(5);
    if (!ob)
        RET(0, 7);
    GBitmap* b = &ob->u.bmp;
    if (!ARG(4))
    {
        if (rd16(bmi + 14) == 0) /* biBitCount 0: describe the bitmap */
        {
            wr32(bmi + 4, (uint32_t)b->w), wr32(bmi + 8, (uint32_t)b->h), wr16(bmi + 12, 1);
            wr16(bmi + 14, (uint16_t)b->bpp), wr32(bmi + 16, (b->bpp == 16 || b->bpp == 32) ? 3u : 0u);
            wr32(bmi + 20, (uint32_t)(b->stride * b->h));
            if (b->bpp == 16 || b->bpp == 32)
                wr32(bmi + 40, b->masks[0]), wr32(bmi + 44, b->masks[1]), wr32(bmi + 48, b->masks[2]);
        }
        else
        {
            int32_t w = (int32_t)rd32(bmi + 4), h = (int32_t)rd32(bmi + 8);
            int bpp = rd16(bmi + 14);
            wr32(bmi + 20, (uint32_t)(((w * bpp + 31) / 32) * 4 * (h < 0 ? -h : h)));
        }
        RET(1, 7);
    }
    GBitmap dst;
    if (!read_bmi(bmi, &dst, ARG(6), d))
        RET(0, 7);
    dst.bits = ARG(4);
    if (dst.bpp <= 8) /* the color table comes from the bitmap */
    {
        int n = b->bpp <= 8 ? b->npal : 0;
        for (int i = 0; i < n && i < (1 << dst.bpp); ++i)
            wr32(bmi + 40 + 4 * (uint32_t)i, b->pal[i]), dst.pal[i] = b->pal[i];
        if (n)
            dst.npal = n;
    }
    uint32_t start = ARG(2), lines = ARG(3);
    int32_t done = 0;
    for (uint32_t k = 0; k < lines && (int32_t)(start + k) < b->h && (int32_t)k < dst.h; ++k, ++done)
    {
        /* scan line start + k counted from the bottom (as DIB scans are) */
        int32_t by = b->h - 1 - (int32_t)(start + k);
        int32_t dy = dst.bottom_up ? dst.h - 1 - (int32_t)k : (int32_t)k;
        if (dst.bottom_up)
            dy = dst.h - 1 - (int32_t)k;
        for (int32_t x = 0; x < b->w && x < dst.w; ++x)
            gdi_put_rgb(&dst, x, dst.bottom_up ? dy : (int32_t)(lines - 1 - k), gdi_get_rgb(b, x, by));
    }
    RET((uint32_t)done, 7);
}

/* SetDIBits(hdc, hbm, start, lines, bits, bmi, usage) */
static void sh_SetDIBits(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* ob = gdi_obj(ARG(1), G_BITMAP);
    GBitmap src;
    if (!ob || !read_bmi(ARG(5), &src, ARG(6), d))
        RET(0, 7);
    src.bits = ARG(4);
    GBitmap* b = &ob->u.bmp;
    uint32_t start = ARG(2), lines = ARG(3);
    int32_t done = 0;
    if ((int32_t)lines < src.h)
        src.h = (int32_t)lines;
    for (uint32_t k = 0; k < lines && (int32_t)(start + k) < b->h; ++k, ++done)
    {
        int32_t by = b->h - 1 - (int32_t)(start + k);   /* scan lines count from the bottom */
        int32_t sy = src.bottom_up ? src.h - 1 - (int32_t)k : (int32_t)(src.h - 1 - (int32_t)k);
        for (int32_t x = 0; x < b->w && x < src.w; ++x)
            gdi_put_rgb(b, x, by, gdi_get_rgb(&src, x, sy));
    }
    RET((uint32_t)done, 7);
}

/* --- lines and paths ---------------------------------------------------------------------------- */
static uint32_t rop2_apply(int rop2, uint32_t pen, uint32_t d)
{
    switch (rop2)
    {
    case 1: return 0;                         /* R2_BLACK */
    case 6: return ~d & 0xFFFFFF;             /* R2_NOT */
    case 7: return (pen ^ d) & 0xFFFFFF;      /* R2_XORPEN */
    case 9: return pen & d;                   /* R2_MASKPEN */
    case 10: return ~(pen ^ d) & 0xFFFFFF;    /* R2_NOTXORPEN */
    case 11: return d;                        /* R2_NOP */
    case 15: return pen | d;                  /* R2_MERGEPEN */
    case 16: return 0xFFFFFF;                 /* R2_WHITE */
    default: return pen;                      /* R2_COPYPEN */
    }
}

static void plot(GObj* d, GBitmap* b, const GRect* clip, int nc, int32_t x, int32_t y, uint32_t rgb, int rop2)
{
    for (int i = 0; i < nc; ++i)
        if (x >= clip[i].l && x < clip[i].r && y >= clip[i].t && y < clip[i].b)
        {
            gdi_put_rgb(b, x, y, rop2 == 13 ? rgb : rop2_apply(rop2, rgb, gdi_get_rgb(b, x, y)));
            return;
        }
    (void)d;
}

/* a line in device coordinates, Bresenham, the last point left out (as LineTo does), width pixels wide */
static void draw_line(GObj* d, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t rgb, int width, int last)
{
    GBitmap* b = gdi_dc_bitmap(d);
    if (!b)
        return;
    GRect clip[MAX_CLIP];
    int nc = gdi_dc_clip(d, clip, MAX_CLIP);
    int32_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    int lo = -(width - 1) / 2, hi = width / 2;
    for (;;)
    {
        if (x0 == x1 && y0 == y1 && !last)
            break;
        for (int oy = lo; oy <= hi; ++oy)
            for (int ox = lo; ox <= hi; ++ox)
                plot(d, b, clip, nc, x0 + ox, y0 + oy, rgb, d->u.dc.s.rop2);
        if (x0 == x1 && y0 == y1)
            break;
        int32_t e2 = 2 * err;
        if (e2 >= dy)
            err += dy, x0 += sx;
        if (e2 <= dx)
            err += dx, y0 += sy;
    }
}

static void path_add(GObj* d, int32_t x, int32_t y, int move)
{
    if (d->u.dc.npath + 3 > d->u.dc.cappath)
    {
        d->u.dc.cappath = d->u.dc.cappath ? d->u.dc.cappath * 2 : 64;
        d->u.dc.path = (int32_t*)realloc(d->u.dc.path, sizeof(int32_t) * (size_t)d->u.dc.cappath);
    }
    d->u.dc.path[d->u.dc.npath++] = move;
    d->u.dc.path[d->u.dc.npath++] = x;
    d->u.dc.path[d->u.dc.npath++] = y;
}

/* MoveToEx(hdc, x, y, &old) */
static void sh_MoveToEx(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 4);
    if (ARG(3))
        wr32(ARG(3), (uint32_t)d->u.dc.s.cur_x), wr32(ARG(3) + 4, (uint32_t)d->u.dc.s.cur_y);
    d->u.dc.s.cur_x = (int32_t)ARG(1), d->u.dc.s.cur_y = (int32_t)ARG(2);
    if (d->u.dc.in_path)
        path_add(d, d->u.dc.s.cur_x, d->u.dc.s.cur_y, 1);
    RET(1, 4);
}

static void sh_LineTo(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 3);
    int32_t x = (int32_t)ARG(1), y = (int32_t)ARG(2);
    if (d->u.dc.in_path)
    {
        if (!d->u.dc.npath)
            path_add(d, d->u.dc.s.cur_x, d->u.dc.s.cur_y, 1);
        path_add(d, x, y, 0);
    }
    else
    {
        GObj* p = gdi_obj(d->u.dc.s.pen, G_PEN);
        if (p && p->u.pen.style != 5)
            draw_line(d, d->u.dc.s.cur_x + d->u.dc.s.vp_x, d->u.dc.s.cur_y + d->u.dc.s.vp_y, x + d->u.dc.s.vp_x,
                y + d->u.dc.s.vp_y, gdi_cr_to_rgb(p->u.pen.color), p->u.pen.width, 0);
    }
    d->u.dc.s.cur_x = x, d->u.dc.s.cur_y = y;
    RET(1, 3);
}

static void sh_GetCurrentPositionEx(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 2);
    wr32(ARG(1), (uint32_t)d->u.dc.s.cur_x), wr32(ARG(1) + 4, (uint32_t)d->u.dc.s.cur_y);
    RET(1, 2);
}

static void sh_BeginPath(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 1);
    d->u.dc.npath = 0, d->u.dc.in_path = 1, d->u.dc.path_widened = 0;
    RET(1, 1);
}
static void sh_EndPath(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 1);
    d->u.dc.in_path = 0;
    RET(1, 1);
}
static void sh_WidenPath(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 1);
    d->u.dc.path_widened = 1;
    RET(1, 1);
}

/* FillPath(hdc): a widened path is its lines at the pen's width; otherwise its figures filled
 * (alternate rule), both in the brush's color */
static void sh_FillPath(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 1);
    int none;
    uint32_t rgb = brush_rgb(d, d->u.dc.s.brush, 0, 0, &none);
    GObj* p = gdi_obj(d->u.dc.s.pen, G_PEN);
    int width = p ? p->u.pen.width : 1;
    int32_t vx = d->u.dc.s.vp_x, vy = d->u.dc.s.vp_y;
    const int32_t* pt = d->u.dc.path;
    int n = d->u.dc.npath / 3;
    if (!none && d->u.dc.path_widened)
    {
        for (int i = 1; i < n; ++i)
            if (!pt[3 * i])
                draw_line(d, pt[3 * i - 2] + vx, pt[3 * i - 1] + vy, pt[3 * i + 1] + vx, pt[3 * i + 2] + vy, rgb, width, 1);
    }
    else if (!none && n > 2)
    {
        GBitmap* b = gdi_dc_bitmap(d);
        GRect clip[MAX_CLIP];
        int nc = b ? gdi_dc_clip(d, clip, MAX_CLIP) : 0;
        int32_t ymin = pt[2], ymax = pt[2];
        for (int i = 0; i < n; ++i)
            ymin = pt[3 * i + 2] < ymin ? pt[3 * i + 2] : ymin, ymax = pt[3 * i + 2] > ymax ? pt[3 * i + 2] : ymax;
        int32_t* xs = (int32_t*)malloc(sizeof(int32_t) * (size_t)(n + 1));
        for (int32_t y = ymin; b && y < ymax; ++y)
        {
            int k = 0, start = 0;
            for (int i = 0; i < n; ++i)
            {
                if (pt[3 * i] && i)
                    start = i;
                int j = (i + 1 < n && !pt[3 * (i + 1)]) ? i + 1 : start; /* the next point, or back to the figure's start */
                int32_t ya = pt[3 * i + 2], yb = pt[3 * j + 2], xa = pt[3 * i + 1], xb = pt[3 * j + 1];
                if ((y >= ya && y < yb) || (y >= yb && y < ya))
                    xs[k++] = xa + (int32_t)((int64_t)(y - ya) * (xb - xa) / (yb - ya));
            }
            qsort(xs, (size_t)k, sizeof *xs, cmp_i32);
            for (int i = 0; i + 1 < k; i += 2)
                for (int32_t x = xs[i]; x < xs[i + 1]; ++x)
                    plot(d, b, clip, nc, x + vx, y + vy, rgb, 13);
        }
        free(xs);
    }
    d->u.dc.npath = 0;
    RET(1, 1);
}

/* --- regions and clipping ----------------------------------------------------------------------- */
static void sh_CreateRectRgn(Guest* g)
{
    uint32_t h = gdi_new_obj(G_REGION);
    if (h)
    {
        GRect r = { (int32_t)ARG(0), (int32_t)ARG(1), (int32_t)ARG(2), (int32_t)ARG(3) };
        if (r.l > r.r)
        {
            int32_t t = r.l;
            r.l = r.r, r.r = t;
        }
        if (r.t > r.b)
        {
            int32_t t = r.t;
            r.t = r.b, r.b = t;
        }
        rgn_set_rect(&gdi_obj(h, G_REGION)->u.rgn, r);
    }
    RET(h, 4);
}

static void sh_SetRectRgn(Guest* g)
{
    GObj* r = gdi_obj(ARG(0), G_REGION);
    if (!r)
        RET(0, 5);
    rgn_set_rect(&r->u.rgn, (GRect){ (int32_t)ARG(1), (int32_t)ARG(2), (int32_t)ARG(3), (int32_t)ARG(4) });
    RET(1, 5);
}

/* CombineRgn(dst, a, b, mode) */
static void sh_CombineRgn(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_REGION);
    GObj* a = gdi_obj(ARG(1), G_REGION);
    GObj* b = gdi_obj(ARG(2), G_REGION);
    int mode = (int)ARG(3);
    if (!d || !a || (mode != 5 && !b))
        RET(0, 4);
    GRgn empty = { 0 };
    rgn_combine(&d->u.rgn, &a->u.rgn, b ? &b->u.rgn : &empty, mode);
    RET(rgn_type(&d->u.rgn), 4);
}

static void sh_OffsetRgn(Guest* g)
{
    GObj* r = gdi_obj(ARG(0), G_REGION);
    if (!r)
        RET(0, 3);
    for (int i = 0; i < r->u.rgn.n; ++i)
    {
        r->u.rgn.r[i].l += (int32_t)ARG(1), r->u.rgn.r[i].r += (int32_t)ARG(1);
        r->u.rgn.r[i].t += (int32_t)ARG(2), r->u.rgn.r[i].b += (int32_t)ARG(2);
    }
    RET(rgn_type(&r->u.rgn), 3);
}

static void sh_GetRgnBox(Guest* g)
{
    GObj* r = gdi_obj(ARG(0), G_REGION);
    if (!r)
        RET(0, 2);
    wr_rect(ARG(1), rgn_box(&r->u.rgn));
    RET(rgn_type(&r->u.rgn), 2);
}

/* GetRegionData(h, size, RGNDATA*): the size needed when the buffer is NULL or short */
static void sh_GetRegionData(Guest* g)
{
    GObj* r = gdi_obj(ARG(0), G_REGION);
    if (!r)
        RET(0, 3);
    uint32_t need = 32 + 16 * (uint32_t)r->u.rgn.n;
    if (!ARG(2) || ARG(1) < need)
        RET(need, 3);
    uint32_t p = ARG(2);
    wr32(p, 32), wr32(p + 4, 1), wr32(p + 8, (uint32_t)r->u.rgn.n), wr32(p + 12, 16 * (uint32_t)r->u.rgn.n);
    wr_rect(p + 16, rgn_box(&r->u.rgn));
    for (int i = 0; i < r->u.rgn.n; ++i)
        wr_rect(p + 32 + 16 * (uint32_t)i, r->u.rgn.r[i]);
    RET(need, 3);
}

/* ExtCreateRegion(xform, size, RGNDATA*): the transform is ignored (EV Nova passes NULL) */
static void sh_ExtCreateRegion(Guest* g)
{
    uint32_t p = ARG(2);
    uint32_t h = gdi_new_obj(G_REGION);
    if (!h)
        RET(0, 3);
    GRgn* r = &gdi_obj(h, G_REGION)->u.rgn;
    uint32_t hs = rd32(p), n = rd32(p + 8);
    for (uint32_t i = 0; i < n; ++i)
        rgn_add(r, rd_rect(p + hs + 16 * i));
    /* the rectangles may overlap: OR them together to keep the region's rectangles disjoint */
    GRgn empty = { 0 };
    GRgn copy = { 0 };
    rgn_copy(&copy, r);
    rgn_combine(r, &copy, &empty, 2);
    rgn_free(&copy);
    RET(h, 3);
}

/* the DC's clip combined with region o (device coordinates) by mode, RGN_COPY with NULL removing it */
static uint32_t select_clip(GObj* d, GObj* o, int mode)
{
    GDCState* s = &d->u.dc.s;
    if (!o)
    {
        if (mode != 5)
            return 0;
        s->has_clip = 0;
        rgn_free(&s->clip);
        return 2; /* SIMPLEREGION: the whole surface */
    }
    if (mode == 5 || !s->has_clip)
    {
        GRgn cur = { 0 };
        if (!s->has_clip)
        {
            GBitmap* b = gdi_dc_bitmap(d);
            rgn_set_rect(&cur, (GRect){ 0, 0, b ? b->w : 0, b ? b->h : 0 });
        }
        else
            rgn_copy(&cur, &s->clip);
        if (mode == 5)
            rgn_copy(&s->clip, &o->u.rgn);
        else
            rgn_combine(&s->clip, &cur, &o->u.rgn, mode);
        rgn_free(&cur);
    }
    else
    {
        GRgn cur = { 0 };
        rgn_copy(&cur, &s->clip);
        rgn_combine(&s->clip, &cur, &o->u.rgn, mode);
        rgn_free(&cur);
    }
    s->has_clip = 1;
    return rgn_type(&s->clip);
}

static void sh_SelectClipRgn(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 2);
    RET(select_clip(d, gdi_obj(ARG(1), G_REGION), 5), 2);
}

static void sh_ExtSelectClipRgn(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 3);
    RET(select_clip(d, gdi_obj(ARG(1), G_REGION), (int)ARG(2)), 3);
}

/* GetClipRgn(hdc, hrgn): 1 with the clip copied into hrgn, 0 when there is none */
static void sh_GetClipRgn(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    GObj* r = gdi_obj(ARG(1), G_REGION);
    if (!d || !r)
        RET(0xFFFFFFFFu, 2);
    if (!d->u.dc.s.has_clip)
        RET(0, 2);
    rgn_copy(&r->u.rgn, &d->u.dc.s.clip);
    RET(1, 2);
}

/* --- printing: none ----------------------------------------------------------------------------- */
static void sh_AbortDoc(Guest* g) { RET(0xFFFFFFFFu, 1); }
static void sh_EndDoc(Guest* g) { RET(0xFFFFFFFFu, 1); }

/* --- USER32's drawing functions ------------------------------------------------------------------ */
static void sh_GetDC(Guest* g) { RET(new_dc(0, ARG(0)), 1); }

static void sh_ReleaseDC(Guest* g)
{
    GObj* d = gdi_obj(ARG(1), G_DC);
    if (!d || d->u.dc.memory)
        RET(0, 2);
    dc_free(d);
    RET(1, 2);
}

/* BeginPaint(hwnd, PAINTSTRUCT*): a DC on the window, the whole client area to paint */
static void sh_BeginPaint(Guest* g)
{
    uint32_t hdc = new_dc(0, ARG(0));
    uint32_t ps = ARG(1), w = 0, h = 0;
    user32_validate(ARG(0));
    user32_client_size(ARG(0), &w, &h);
    memset(GUEST_PTR(ps), 0, 64);
    wr32(ps, hdc);
    wr_rect(ps + 8, (GRect){ 0, 0, (int32_t)w, (int32_t)h });
    RET(hdc, 2);
}

static void sh_EndPaint(Guest* g)
{
    GObj* d = gdi_obj(rd32(ARG(1)), G_DC);
    if (d && !d->u.dc.memory)
        dc_free(d);
    RET(1, 2);
}

/* the system colors FillRect takes as COLOR_x + 1 */
static uint32_t sys_color(uint32_t i)
{
    static const uint32_t c[31] = { 0xC8D0D4, 0x3A6EA5, 0x6A240A, 0x808080, 0xC8D0D4, 0xFFFFFF, 0x000000, 0x000000,
                                    0x000000, 0xFFFFFF, 0xC8D0D4, 0xC8D0D4, 0x808080, 0x6A240A, 0xFFFFFF, 0xC8D0D4,
                                    0x808080, 0x808080, 0x000000, 0xC8D0D4, 0xFFFFFF, 0x404040, 0xC8D0D4, 0x000000,
                                    0xE1FFFF, 0xB5B5B5, 0x800000, 0xF0CAA6, 0xC0C0C0, 0xFF0000, 0xC8D0D4 };
    return i < 31 ? c[i] : 0;
}

/* FillRect(hdc, rect, brush) */
static void sh_FillRect(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 3);
    GRect r = rd_rect(ARG(1));
    r.l += d->u.dc.s.vp_x, r.r += d->u.dc.s.vp_x, r.t += d->u.dc.s.vp_y, r.b += d->u.dc.s.vp_y;
    uint32_t brush = ARG(2);
    if (brush && brush <= 31) /* a system color + 1 */
    {
        static uint32_t sys_brush[32];
        if (!sys_brush[brush])
        {
            sys_brush[brush] = gdi_new_obj(G_BRUSH);
            GObj* b = gdi_obj(sys_brush[brush], G_BRUSH);
            b->stock = 1;
            b->u.brush.color = gdi_rgb_to_cr(sys_color(brush - 1));
        }
        brush = sys_brush[brush];
    }
    fill_device_rect(d, r, brush, 0xF0);
    RET(1, 3);
}

static void sh_InvertRect(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 2);
    GRect r = rd_rect(ARG(1));
    r.l += d->u.dc.s.vp_x, r.r += d->u.dc.s.vp_x, r.t += d->u.dc.s.vp_y, r.b += d->u.dc.s.vp_y;
    fill_device_rect(d, r, d->u.dc.s.brush, 0x55); /* DSTINVERT */
    RET(1, 2);
}

static void sh_EqualRect(Guest* g)
{
    GRect a = rd_rect(ARG(0)), b = rd_rect(ARG(1));
    RET(a.l == b.l && a.t == b.t && a.r == b.r && a.b == b.b, 2);
}

static const ShimDef GDI32[] = {
    { "gdi32.dll", "GetStockObject", sh_GetStockObject },
    { "gdi32.dll", "GetObjectType", sh_GetObjectType },
    { "gdi32.dll", "GetObjectA", sh_GetObjectA },
    { "gdi32.dll", "DeleteObject", sh_DeleteObject },
    { "gdi32.dll", "CreateSolidBrush", sh_CreateSolidBrush },
    { "gdi32.dll", "CreatePatternBrush", sh_CreatePatternBrush },
    { "gdi32.dll", "CreatePen", sh_CreatePen },
    { "gdi32.dll", "CreateBitmap", sh_CreateBitmap },
    { "gdi32.dll", "CreateCompatibleBitmap", sh_CreateCompatibleBitmap },
    { "gdi32.dll", "CreateDIBSection", sh_CreateDIBSection },
    { "gdi32.dll", "CreateCompatibleDC", sh_CreateCompatibleDC },
    { "gdi32.dll", "DeleteDC", sh_DeleteDC },
    { "gdi32.dll", "SelectObject", sh_SelectObject },
    { "gdi32.dll", "GetCurrentObject", sh_GetCurrentObject },
    { "gdi32.dll", "SaveDC", sh_SaveDC },
    { "gdi32.dll", "RestoreDC", sh_RestoreDC },
    { "gdi32.dll", "GdiFlush", sh_GdiFlush },
    { "gdi32.dll", "SetTextColor", sh_SetTextColor },
    { "gdi32.dll", "SetBkColor", sh_SetBkColor },
    { "gdi32.dll", "SetBkMode", sh_SetBkMode },
    { "gdi32.dll", "SetROP2", sh_SetROP2 },
    { "gdi32.dll", "SetTextAlign", sh_SetTextAlign },
    { "gdi32.dll", "SetMapMode", sh_SetMapMode },
    { "gdi32.dll", "GetTextColor", sh_GetTextColor },
    { "gdi32.dll", "GetBkColor", sh_GetBkColor },
    { "gdi32.dll", "GetMapMode", sh_GetMapMode },
    { "gdi32.dll", "SetViewportOrgEx", sh_SetViewportOrgEx },
    { "gdi32.dll", "DPtoLP", sh_DPtoLP },
    { "gdi32.dll", "LPtoDP", sh_LPtoDP },
    { "gdi32.dll", "GetDeviceCaps", sh_GetDeviceCaps },
    { "gdi32.dll", "CreatePalette", sh_CreatePalette },
    { "gdi32.dll", "SetPaletteEntries", sh_SetPaletteEntries },
    { "gdi32.dll", "SelectPalette", sh_SelectPalette },
    { "gdi32.dll", "RealizePalette", sh_RealizePalette },
    { "gdi32.dll", "SetDIBColorTable", sh_SetDIBColorTable },
    { "gdi32.dll", "GetDIBColorTable", sh_GetDIBColorTable },
    { "gdi32.dll", "SetDeviceGammaRamp", sh_SetDeviceGammaRamp },
    { "gdi32.dll", "GetDeviceGammaRamp", sh_GetDeviceGammaRamp },
    { "gdi32.dll", "GetPixel", sh_GetPixel },
    { "gdi32.dll", "SetPixel", sh_SetPixel },
    { "gdi32.dll", "SetPixelV", sh_SetPixelV },
    { "gdi32.dll", "BitBlt", sh_BitBlt },
    { "gdi32.dll", "StretchBlt", sh_StretchBlt },
    { "gdi32.dll", "StretchDIBits", sh_StretchDIBits },
    { "gdi32.dll", "SetDIBitsToDevice", sh_SetDIBitsToDevice },
    { "gdi32.dll", "GetDIBits", sh_GetDIBits },
    { "gdi32.dll", "SetDIBits", sh_SetDIBits },
    { "gdi32.dll", "MoveToEx", sh_MoveToEx },
    { "gdi32.dll", "LineTo", sh_LineTo },
    { "gdi32.dll", "GetCurrentPositionEx", sh_GetCurrentPositionEx },
    { "gdi32.dll", "BeginPath", sh_BeginPath },
    { "gdi32.dll", "EndPath", sh_EndPath },
    { "gdi32.dll", "WidenPath", sh_WidenPath },
    { "gdi32.dll", "FillPath", sh_FillPath },
    { "gdi32.dll", "CreateRectRgn", sh_CreateRectRgn },
    { "gdi32.dll", "SetRectRgn", sh_SetRectRgn },
    { "gdi32.dll", "CombineRgn", sh_CombineRgn },
    { "gdi32.dll", "OffsetRgn", sh_OffsetRgn },
    { "gdi32.dll", "GetRgnBox", sh_GetRgnBox },
    { "gdi32.dll", "GetRegionData", sh_GetRegionData },
    { "gdi32.dll", "ExtCreateRegion", sh_ExtCreateRegion },
    { "gdi32.dll", "SelectClipRgn", sh_SelectClipRgn },
    { "gdi32.dll", "ExtSelectClipRgn", sh_ExtSelectClipRgn },
    { "gdi32.dll", "GetClipRgn", sh_GetClipRgn },
    { "gdi32.dll", "AbortDoc", sh_AbortDoc },
    { "gdi32.dll", "EndDoc", sh_EndDoc },
    { "msimg32.dll", "TransparentBlt", sh_TransparentBlt },
    { "user32.dll", "GetDC", sh_GetDC },
    { "user32.dll", "ReleaseDC", sh_ReleaseDC },
    { "user32.dll", "BeginPaint", sh_BeginPaint },
    { "user32.dll", "EndPaint", sh_EndPaint },
    { "user32.dll", "FillRect", sh_FillRect },
    { "user32.dll", "InvertRect", sh_InvertRect },
    { "user32.dll", "EqualRect", sh_EqualRect },
    { NULL, NULL, NULL },
};

void gdi_init(const char* game_dir_guest)
{
    g_objs = (GObj*)calloc(GDI_MAX, sizeof *g_objs);
    /* the stock objects */
    static const uint32_t brush_colors[5] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000 };
    for (int i = 0; i < 5; ++i)
    {
        g_stock[i] = gdi_new_obj(G_BRUSH);
        gdi_obj(g_stock[i], G_BRUSH)->u.brush.color = brush_colors[i];
    }
    g_stock[5] = gdi_new_obj(G_BRUSH);
    gdi_obj(g_stock[5], G_BRUSH)->u.brush.style = 1; /* NULL_BRUSH */
    static const uint32_t pen_colors[3] = { 0xFFFFFF, 0x000000, 0x000000 };
    for (int i = 0; i < 3; ++i)
    {
        g_stock[6 + i] = gdi_new_obj(G_PEN);
        GObj* p = gdi_obj(g_stock[6 + i], G_PEN);
        p->u.pen.color = pen_colors[i], p->u.pen.width = 1, p->u.pen.style = i == 2 ? 5 : 0; /* NULL_PEN */
    }
    gdi_text_init(game_dir_guest);
    for (int i = 10; i <= 17; ++i)
        if (i != 15)
        {
            g_stock[i] = gdi_new_obj(G_FONT);
            gdi_obj(g_stock[i], G_FONT)->u.font = gdi_default_font();
        }
    g_stock[15] = gdi_new_obj(G_PALETTE); /* DEFAULT_PALETTE: the 20 static colors */
    {
        GObj* p = gdi_obj(g_stock[15], G_PALETTE);
        uint32_t pal[256];
        int n;
        default_palette(pal, &n);
        for (int i = 0; i < 20; ++i)
        {
            uint32_t c = pal[i < 10 ? i : 236 + i];
            p->u.pal.entries[i] = ((c >> 16) & 0xFF) | (c & 0xFF00) | ((c & 0xFF) << 16);
        }
        p->u.pal.n = 20;
    }
    g_stock[18] = g_stock[0], g_stock[19] = g_stock[7]; /* DC_BRUSH, DC_PEN */
    for (int i = 0; i < 20; ++i)
        if (g_stock[i])
            gdi_obj(g_stock[i], 0)->stock = 1;
    g_default_bitmap = new_bitmap(1, 1, 1, 0, 0);
    gdi_obj(g_default_bitmap, G_BITMAP)->stock = 1;
    thunk_register(GDI32);
    gdi_text_shims();
}
