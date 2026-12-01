/* DirectDraw (ddraw.dll) in software, as EV Nova uses it: the game loads DDRAW.DLL by name and
 * looks up DirectDrawCreate and DirectDrawEnumerate(Ex)A, then works through IDirectDraw,
 * IDirectDraw2 and IDirectDraw4 (QueryInterface), surfaces (a primary with a flip chain in full
 * screen; a primary with a clipper and an off-screen back buffer in a window), a palette, and
 * Lock / Blt / BltFast / Flip / GetDC.
 *
 * Every surface's pixels are guest memory (the game writes them directly once locked). The
 * primary is the screen: the display mode the game set, or in a window the desktop, of which the
 * game's window shows its client rectangle. Whenever the primary changes (a flip, a blit to it, an
 * unlock, a released DC, new palette entries) that part goes to present_frame.
 *
 * COM objects are 12 bytes of guest memory: the vtable, our object's index, and the interface
 * version the pointer is (1, 2 or 4: which descriptions and argument counts it takes). Every method
 * is a named thunk, so one with no implementation stops the run with its name. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evn.h"
#include "gdi.h"
#include "gthread.h"
#include "plat.h"
#include "gwin.h"
#include "k32.h"
#include "thunk.h"
#include "shell.h"
#include "user32.h"

#define DD_OK 0u
#define E_NOINTERFACE 0x80004002u
#define DDERR_UNSUPPORTED 0x80004001u
#define DDERR_INVALIDPARAMS 0x80070057u
#define DDERR_OUTOFMEMORY 0x8007000Eu
#define DDERR_ALREADYINITIALIZED 0x88760005u
#define DDERR_NOCOLORKEY 0x887600D7u
#define DDERR_NOCLIPPERATTACHED 0x887600CDu
#define DDERR_NOPALETTEATTACHED 0x887600DCu
#define DDERR_NOTFOUND 0x887600FFu
#define DDERR_NOTLOCKED 0x88760248u

/* DDSD_ */
#define SD_CAPS 0x1u
#define SD_HEIGHT 0x2u
#define SD_WIDTH 0x4u
#define SD_PITCH 0x8u
#define SD_BACKBUFFERCOUNT 0x20u
#define SD_LPSURFACE 0x800u
#define SD_PIXELFORMAT 0x1000u
#define SD_CKDESTBLT 0x4000u
#define SD_CKSRCBLT 0x10000u
#define SD_REFRESHRATE 0x40000u
/* DDSCAPS_ */
#define CAPS_BACKBUFFER 0x4u
#define CAPS_COMPLEX 0x8u
#define CAPS_FLIP 0x10u
#define CAPS_FRONTBUFFER 0x20u
#define CAPS_OFFSCREENPLAIN 0x40u
#define CAPS_PRIMARYSURFACE 0x200u
#define CAPS_SYSTEMMEMORY 0x800u
#define CAPS_VIDEOMEMORY 0x4000u
#define CAPS_VISIBLE 0x8000u
#define CAPS_LOCALVIDMEM 0x10000000u
/* DDPF_ */
#define PF_PALETTEINDEXED8 0x20u
#define PF_RGB 0x40u
/* DDBLT_ */
#define BLT_COLORFILL 0x400u
#define BLT_DDFX 0x800u
#define BLT_KEYDEST 0x2000u
#define BLT_KEYDESTOVERRIDE 0x4000u
#define BLT_KEYSRC 0x8000u
#define BLT_KEYSRCOVERRIDE 0x10000u
#define BLT_ROP 0x20000u
/* DDBLTFAST_ */
#define BLTFAST_SRCCOLORKEY 0x1u
#define BLTFAST_DESTCOLORKEY 0x2u
/* DDCKEY_ */
#define CKEY_DESTBLT 0x2u
#define CKEY_SRCBLT 0x8u

enum
{
    K_FREE,
    K_DD,
    K_SURF,
    K_PAL,
    K_CLIP,
};

typedef struct Obj
{
    int kind;
    uint32_t refs;
    uint32_t com[3]; /* the guest COM pointers: a DirectDraw's v1, v2, v4 faces; others use [0] */
    /* surface */
    int version; /* 1: DDSURFACEDESC (108 bytes), 4: DDSURFACEDESC2 (124) */
    uint32_t caps;
    int32_t w, h, pitch, bpp;
    uint32_t bits;
    int own_bits;
    uint32_t masks[3];
    int back;  /* the next surface of the flip chain */
    int chain; /* a back buffer: the front surface whose chain it is in */
    int pal, clip;
    int ck_src, ck_dst;
    uint32_t ck_src_lo, ck_src_hi, ck_dst_lo, ck_dst_hi;
    uint32_t hdc;
    int locks;
    /* palette: PALETTEENTRY (R, G, B, flags) as given */
    uint32_t entries[256];
    int nentries;
    uint32_t pal_caps;
    /* clipper */
    uint32_t hwnd;
} Obj;

#define MAX_OBJ 2048
static Obj* g_obj;

static struct
{
    uint32_t hwnd; /* SetCooperativeLevel's window */
    int exclusive; /* DDSCL_FULLSCREEN */
    int mode_set;
    int32_t w, h, bpp;
    uint32_t hz;
    int primary;
    uint32_t vt_dd[3], vt_surf, vt_pal, vt_clip;
    uint32_t str_desc, str_name;
} g_dd;

/* --- objects ------------------------------------------------------------------------------------ */
static uint32_t make_com(uint32_t vtbl, int idx, int version)
{
    uint32_t p = gheap_alloc(12, 1);
    wr32(p, vtbl), wr32(p + 4, (uint32_t)idx), wr32(p + 8, (uint32_t)version);
    return p;
}

static int new_obj(int kind)
{
    for (int i = 1; i < MAX_OBJ; ++i)
        if (g_obj[i].kind == K_FREE)
        {
            memset(&g_obj[i], 0, sizeof g_obj[i]);
            g_obj[i].kind = kind;
            g_obj[i].refs = 1;
            return i;
        }
    rt_log("[ddraw] out of objects\n");
    return 0;
}

/* the object behind a COM pointer, if it is of that kind */
static Obj* obj_of(uint32_t com, int kind)
{
    if (!com)
        return NULL;
    uint32_t i = rd32(com + 4);
    if (i == 0 || i >= MAX_OBJ || g_obj[i].kind != kind)
        return NULL;
    return &g_obj[i];
}

static int idx_of(const Obj* o) { return o ? (int)(o - g_obj) : 0; }
static int com_version(uint32_t com) { return (int)rd32(com + 8); }

#define SELF(kind_, nargs_)                         \
    Obj* o = obj_of(ARG(0), kind_);                 \
    if (!o)                                         \
        RET(DDERR_INVALIDPARAMS, nargs_);

/* --- formats and the display -------------------------------------------------------------------- */
static void masks_for(int bpp, uint32_t m[3])
{
    if (bpp == 16)
        m[0] = 0xF800, m[1] = 0x07E0, m[2] = 0x001F;
    else if (bpp == 24 || bpp == 32)
        m[0] = 0xFF0000, m[1] = 0xFF00, m[2] = 0xFF;
    else
        m[0] = m[1] = m[2] = 0;
}

/* the display: the mode the game set, else the desktop (at 32 bits) */
static void display(int32_t* w, int32_t* h, int32_t* bpp, uint32_t* hz)
{
    if (g_dd.mode_set)
    {
        *w = g_dd.w, *h = g_dd.h, *bpp = g_dd.bpp, *hz = g_dd.hz ? g_dd.hz : 60;
        return;
    }
    uint32_t dw = 1920, dh = 1080, dhz = 60;
    user32_desktop_mode(&dw, &dh, &dhz);
    *w = (int32_t)dw, *h = (int32_t)dh, *bpp = 32, *hz = dhz;
}

static void write_pf(uint32_t pf, int bpp, const uint32_t m[3])
{
    memset(GUEST_PTR(pf), 0, 32);
    wr32(pf, 32);
    wr32(pf + 4, bpp == 8 ? PF_PALETTEINDEXED8 | PF_RGB : PF_RGB);
    wr32(pf + 12, (uint32_t)bpp);
    wr32(pf + 16, m[0]), wr32(pf + 20, m[1]), wr32(pf + 24, m[2]);
}

/* a DDSURFACEDESC(2) as dwSize says, for a surface (lpSurface given when locked) */
static void fill_desc(Obj* o, uint32_t d, uint32_t lp)
{
    uint32_t size = rd32(d);
    if (size != 108 && size != 124)
        size = o->version == 4 ? 124 : 108;
    memset(GUEST_PTR(d), 0, size);
    wr32(d, size);
    uint32_t flags = SD_CAPS | SD_HEIGHT | SD_WIDTH | SD_PITCH | SD_PIXELFORMAT;
    wr32(d + 8, (uint32_t)o->h), wr32(d + 12, (uint32_t)o->w), wr32(d + 16, (uint32_t)o->pitch);
    int n = 0;
    for (Obj* b = o->back ? &g_obj[o->back] : NULL; b && b != o && n < 8; b = b->back ? &g_obj[b->back] : NULL)
        ++n;
    if (n && !o->chain)
        flags |= SD_BACKBUFFERCOUNT, wr32(d + 20, (uint32_t)n);
    if (lp)
        flags |= SD_LPSURFACE, wr32(d + 36, lp);
    if (o->ck_dst)
        flags |= SD_CKDESTBLT, wr32(d + 48, o->ck_dst_lo), wr32(d + 52, o->ck_dst_hi);
    if (o->ck_src)
        flags |= SD_CKSRCBLT, wr32(d + 64, o->ck_src_lo), wr32(d + 68, o->ck_src_hi);
    write_pf(d + 72, o->bpp, o->masks);
    wr32(d + 104, o->caps);
    wr32(d + 4, flags);
}

/* the palette's colors as 0x00RRGGBB */
static int pal_rgb(const Obj* p, uint32_t* out)
{
    if (!p)
        return 0;
    for (int i = 0; i < p->nentries; ++i)
    {
        uint32_t e = p->entries[i];
        out[i] = ((e & 0xFF) << 16) | (e & 0xFF00) | ((e >> 16) & 0xFF);
    }
    return p->nentries;
}

/* a surface as a GDI bitmap (for format conversion) */
static void view(const Obj* s, GBitmap* b)
{
    memset(b, 0, sizeof *b);
    b->bits = s->bits, b->w = s->w, b->h = s->h, b->bpp = s->bpp, b->stride = s->pitch, b->dib = 1;
    memcpy(b->masks, s->masks, sizeof b->masks);
    if (s->bpp <= 8)
    {
        b->npal = pal_rgb(s->pal ? &g_obj[s->pal] : (g_dd.primary ? (g_obj[g_dd.primary].pal ? &g_obj[g_obj[g_dd.primary].pal] : NULL) : NULL), b->pal);
        if (!b->npal)
        {
            for (int i = 0; i < 256; ++i)
                b->pal[i] = (uint32_t)i * 0x010101u;
            b->npal = 256;
        }
    }
}

/* --- presenting --------------------------------------------------------------------------------- */
static int is_visible(const Obj* s)
{
    return g_dd.primary && idx_of(s) == g_dd.primary;
}

/* the part of the primary that shows: in a window, its client rectangle */
static GRect shown_rect(const Obj* p)
{
    GRect r = { 0, 0, p->w, p->h };
    uint32_t hwnd = g_dd.hwnd;
    if (p->clip && g_obj[p->clip].hwnd)
        hwnd = g_obj[p->clip].hwnd;
    if (!g_dd.exclusive && hwnd)
    {
        int32_t x = 0, y = 0;
        uint32_t w = 0, h = 0;
        user32_client_origin(hwnd, &x, &y);
        user32_client_size(hwnd, &w, &h);
        if (w && h)
            r = (GRect){ x, y, x + (int32_t)w, y + (int32_t)h };
    }
    if (r.l < 0)
        r.l = 0;
    if (r.t < 0)
        r.t = 0;
    if (r.r > p->w)
        r.r = p->w;
    if (r.b > p->h)
        r.b = p->h;
    return r;
}

static void present(void)
{
    if (!g_dd.primary)
        return;
    Obj* p = &g_obj[g_dd.primary];
    GRect r = shown_rect(p);
    int w = r.r - r.l, h = r.b - r.t;
    if (w <= 0 || h <= 0)
        return;
    static uint32_t* buf;
    static size_t cap;
    if ((size_t)w * (size_t)h > cap)
    {
        cap = (size_t)w * (size_t)h;
        buf = (uint32_t*)realloc(buf, cap * 4);
    }
    GBitmap b;
    view(p, &b);
    for (int y = 0; y < h; ++y)
    {
        uint32_t* out = buf + (size_t)y * (size_t)w;
        const unsigned char* row = GUEST_PTR(p->bits + (uint32_t)((r.t + y) * p->pitch));
        if (p->bpp == 32 && p->masks[0] == 0xFF0000u && p->masks[1] == 0xFF00u)
        {
            memcpy(out, row + 4 * r.l, (size_t)w * 4);
            for (int x = 0; x < w; ++x)
                out[x] &= 0xFFFFFFu;
        }
        else if (p->bpp == 16) /* the game's mode: by a table, built once for the masks */
        {
            static uint32_t lut[65536], lut_masks[3];
            static int lut_ok;
            if (!lut_ok || memcmp(lut_masks, b.masks, sizeof lut_masks))
            {
                memcpy(lut_masks, b.masks, sizeof lut_masks);
                for (uint32_t v = 0; v < 65536; ++v)
                    lut[v] = gdi_rgb16(v, b.masks);
                lut_ok = 1;
            }
            const unsigned char* q = row + 2 * r.l;
            for (int x = 0; x < w; ++x)
                out[x] = lut[(uint32_t)q[2 * x] | ((uint32_t)q[2 * x + 1] << 8)];
        }
        else
            for (int x = 0; x < w; ++x)
                out[x] = gdi_get_rgb(&b, r.l + x, r.t + y);
    }
    const uint16_t* ramp = gdi_gamma_ramp();
    if (ramp)
        for (size_t i = 0; i < (size_t)w * (size_t)h; ++i)
        {
            uint32_t v = buf[i];
            buf[i] = ((uint32_t)(ramp[(v >> 16) & 0xFF] >> 8) << 16) | ((uint32_t)(ramp[256 + ((v >> 8) & 0xFF)] >> 8) << 8) |
                (uint32_t)(ramp[512 + (v & 0xFF)] >> 8);
        }
    /* EVN_TRACE_FRAMES=1 (checking the game's pace): each frame shown, with its time and a hash of
     * every 61st pixel, so a run's animation can be timed from the log */
    static int trace = -1;
    if (trace < 0)
        trace = getenv("EVN_TRACE_FRAMES") && *getenv("EVN_TRACE_FRAMES") == '1';
    if (trace)
    {
        uint32_t hsh = 2166136261u;
        for (size_t i = 0; i < (size_t)w * (size_t)h; i += 61)
            hsh = (hsh ^ buf[i]) * 16777619u;
        rt_log("[frame] %llu ms %08x\n", (unsigned long long)(k32_game_ns() / 1000000u), hsh);
    }
    present_frame(buf, w, h);
}

/* --- surfaces ----------------------------------------------------------------------------------- */
static int new_surface(int version, int32_t w, int32_t h, int bpp, const uint32_t masks[3], uint32_t caps)
{
    int i = new_obj(K_SURF);
    if (!i)
        return 0;
    Obj* s = &g_obj[i];
    s->version = version, s->w = w, s->h = h, s->bpp = bpp, s->caps = caps;
    memcpy(s->masks, masks, sizeof s->masks);
    s->pitch = ((w * ((bpp + 7) / 8)) + 7) & ~7;
    s->bits = gheap_alloc((uint32_t)(s->pitch * h), 1);
    s->own_bits = 1;
    if (!s->bits)
    {
        s->kind = K_FREE;
        return 0;
    }
    s->com[0] = make_com(g_dd.vt_surf, i, version);
    return i;
}

static void release_obj(Obj* o);

static void free_surface(Obj* s)
{
    if (s->hdc)
        gdi_release_memory_dc(s->hdc), s->hdc = 0;
    if (s->own_bits)
        gheap_free(s->bits);
    if (s->pal)
        release_obj(&g_obj[s->pal]);
    if (s->clip)
        release_obj(&g_obj[s->clip]);
    if (idx_of(s) == g_dd.primary)
        g_dd.primary = 0;
    /* a front surface takes its flip chain with it */
    int b = s->back;
    s->back = 0;
    while (b && b != idx_of(s) && g_obj[b].kind == K_SURF && g_obj[b].chain == idx_of(s))
    {
        int next = g_obj[b].back;
        g_obj[b].back = 0, g_obj[b].chain = 0, g_obj[b].refs = 1;
        release_obj(&g_obj[b]);
        b = next;
    }
}

static void release_obj(Obj* o)
{
    if (!o || o->kind == K_FREE || !o->refs)
        return;
    if (--o->refs)
        return;
    if (o->kind == K_SURF)
        free_surface(o);
    for (int i = 0; i < 3; ++i)
        if (o->com[i])
            gheap_free(o->com[i]);
    o->kind = K_FREE;
}

static GRect rd_rect(uint32_t a) { return (GRect){ (int32_t)rd32(a), (int32_t)rd32(a + 4), (int32_t)rd32(a + 8), (int32_t)rd32(a + 12) }; }

static GRect isect(GRect a, GRect b)
{
    GRect r = { a.l > b.l ? a.l : b.l, a.t > b.t ? a.t : b.t, a.r < b.r ? a.r : b.r, a.b < b.b ? a.b : b.b };
    return r;
}

static inline uint32_t px_get(const unsigned char* row, int32_t x, int bpp)
{
    switch (bpp)
    {
    case 8: return row[x];
    case 16: return (uint32_t)row[2 * x] | ((uint32_t)row[2 * x + 1] << 8);
    case 24: return (uint32_t)row[3 * x] | ((uint32_t)row[3 * x + 1] << 8) | ((uint32_t)row[3 * x + 2] << 16);
    default:
    {
        uint32_t v;
        memcpy(&v, row + 4 * x, 4);
        return v;
    }
    }
}

static inline void px_put(unsigned char* row, int32_t x, int bpp, uint32_t v)
{
    switch (bpp)
    {
    case 8: row[x] = (unsigned char)v; break;
    case 16: row[2 * x] = (unsigned char)v, row[2 * x + 1] = (unsigned char)(v >> 8); break;
    case 24: row[3 * x] = (unsigned char)v, row[3 * x + 1] = (unsigned char)(v >> 8), row[3 * x + 2] = (unsigned char)(v >> 16); break;
    default: memcpy(row + 4 * x, &v, 4); break;
    }
}

static GRect dest_bounds(const Obj* d)
{
    GRect b = { 0, 0, d->w, d->h };
    if (d->clip && is_visible(d))
        b = isect(b, shown_rect(d));
    return b;
}

static void color_fill(Obj* d, GRect r, uint32_t v)
{
    r = isect(r, dest_bounds(d));
    if (d->bpp < 32)
        v &= (1u << d->bpp) - 1;
    for (int32_t y = r.t; y < r.b; ++y)
    {
        unsigned char* row = GUEST_PTR(d->bits + (uint32_t)(y * d->pitch));
        for (int32_t x = r.l; x < r.r; ++x)
            px_put(row, x, d->bpp, v);
    }
}

/* src rectangle sr of s to rectangle dr of d, stretched nearest-neighbour; key_src / key_dst
 * (ranges, inclusive) when set; mirrored by DDBLTFX_MIRRORLEFTRIGHT 2 / MIRRORUPDOWN 4 */
static void copy_rect(Obj* d, GRect dr, Obj* s, GRect sr, int clip, const uint32_t* key_src, const uint32_t* key_dst, uint32_t mirror)
{
    int32_t dw = dr.r - dr.l, dh = dr.b - dr.t, sw = sr.r - sr.l, sh = sr.b - sr.t;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return;
    GRect c = isect(dr, clip ? dest_bounds(d) : (GRect){ 0, 0, d->w, d->h });
    if (c.l >= c.r || c.t >= c.b)
        return;
    int same_fmt = s->bpp == d->bpp && (s->bpp == 8 || !memcmp(s->masks, d->masks, sizeof s->masks));
    int straight = dw == sw && dh == sh && !mirror;
    if (same_fmt && straight && !key_src && !key_dst)
    {
        int bytes = (d->bpp + 7) / 8;
        int32_t ox = c.l - dr.l, oy = c.t - dr.t;
        int32_t n = c.r - c.l;
        if (sr.l + ox + n > s->w)
            n = s->w - (sr.l + ox);
        if (n <= 0 || sr.l + ox < 0)
            return;
        int up = s == d && sr.t < dr.t; /* the same surface, moving down: rows from the bottom */
        for (int32_t k = 0; k < c.b - c.t; ++k)
        {
            int32_t y = up ? c.b - 1 - k : c.t + k;
            int32_t sy = sr.t + oy + (y - c.t);
            if (sy < 0 || sy >= s->h)
                continue;
            memmove(GUEST_PTR(d->bits + (uint32_t)(y * d->pitch + c.l * bytes)),
                GUEST_PTR(s->bits + (uint32_t)(sy * s->pitch + (sr.l + ox) * bytes)), (size_t)(n * bytes));
        }
        return;
    }
    GBitmap sv, dv;
    if (!same_fmt)
        view(s, &sv), view(d, &dv);
    for (int32_t y = c.t; y < c.b; ++y)
    {
        int32_t ry = y - dr.t;
        int32_t sy = sr.t + ((mirror & 4) ? (dh - 1 - ry) : ry) * sh / dh;
        if (sy < 0 || sy >= s->h)
            continue;
        const unsigned char* srow = GUEST_PTR(s->bits + (uint32_t)(sy * s->pitch));
        unsigned char* drow = GUEST_PTR(d->bits + (uint32_t)(y * d->pitch));
        for (int32_t x = c.l; x < c.r; ++x)
        {
            int32_t rx = x - dr.l;
            int32_t sx = sr.l + ((mirror & 2) ? (dw - 1 - rx) : rx) * sw / dw;
            if (sx < 0 || sx >= s->w)
                continue;
            uint32_t v = px_get(srow, sx, s->bpp);
            if (key_src && v >= key_src[0] && v <= key_src[1])
                continue;
            if (key_dst)
            {
                uint32_t dvv = px_get(drow, x, d->bpp);
                if (dvv < key_dst[0] || dvv > key_dst[1])
                    continue;
            }
            if (same_fmt)
                px_put(drow, x, d->bpp, v);
            else
                gdi_put_rgb(&dv, x, y, gdi_get_rgb(&sv, sx, sy));
        }
    }
}

/* Blt(this, dst rect, src, src rect, flags, DDBLTFX*) */
static void surf_Blt(Guest* g)
{
    SELF(K_SURF, 6);
    uint32_t flags = ARG(4), fx = ARG(5);
    Obj* s = ARG(2) ? obj_of(ARG(2), K_SURF) : NULL;
    GRect dr = ARG(1) ? rd_rect(ARG(1)) : (GRect){ 0, 0, o->w, o->h };
    if (flags & BLT_COLORFILL)
        color_fill(o, dr, fx ? rd32(fx + 80) : 0);
    else if ((flags & BLT_ROP) && fx && rd32(fx + 8) != 0xCC0020u)
    {
        uint32_t rop = rd32(fx + 8);
        if (rop == 0x000042u) /* BLACKNESS */
            color_fill(o, dr, 0);
        else if (rop == 0xFF0062u) /* WHITENESS */
            color_fill(o, dr, 0xFFFFFFFFu);
        else
            rt_log("[ddraw] Blt with raster operation %06x: not done\n", rop);
    }
    else if (s)
    {
        GRect sr = ARG(3) ? rd_rect(ARG(3)) : (GRect){ 0, 0, s->w, s->h };
        uint32_t ks[2], kd[2];
        const uint32_t *key_src = NULL, *key_dst = NULL;
        if ((flags & BLT_KEYSRCOVERRIDE) && fx)
            ks[0] = rd32(fx + 92), ks[1] = rd32(fx + 96), key_src = ks;
        else if ((flags & BLT_KEYSRC) && s->ck_src)
            ks[0] = s->ck_src_lo, ks[1] = s->ck_src_hi, key_src = ks;
        if ((flags & BLT_KEYDESTOVERRIDE) && fx)
            kd[0] = rd32(fx + 84), kd[1] = rd32(fx + 88), key_dst = kd;
        else if ((flags & BLT_KEYDEST) && o->ck_dst)
            kd[0] = o->ck_dst_lo, kd[1] = o->ck_dst_hi, key_dst = kd;
        uint32_t mirror = (flags & BLT_DDFX) && fx ? rd32(fx + 4) & 6 : 0;
        copy_rect(o, dr, s, sr, 1, key_src, key_dst, mirror);
    }
    if (is_visible(o))
        present();
    RET(DD_OK, 6);
}

/* BltFast(this, x, y, src, src rect, flags) */
static void surf_BltFast(Guest* g)
{
    SELF(K_SURF, 6);
    Obj* s = obj_of(ARG(3), K_SURF);
    if (!s)
        RET(DDERR_INVALIDPARAMS, 6);
    GRect sr = ARG(4) ? rd_rect(ARG(4)) : (GRect){ 0, 0, s->w, s->h };
    int32_t x = (int32_t)ARG(1), y = (int32_t)ARG(2);
    GRect dr = { x, y, x + (sr.r - sr.l), y + (sr.b - sr.t) };
    uint32_t ks[2] = { s->ck_src_lo, s->ck_src_hi }, kd[2] = { o->ck_dst_lo, o->ck_dst_hi };
    copy_rect(o, dr, s, sr, 0, (ARG(5) & BLTFAST_SRCCOLORKEY) && s->ck_src ? ks : NULL,
        (ARG(5) & BLTFAST_DESTCOLORKEY) && o->ck_dst ? kd : NULL, 0);
    if (is_visible(o))
        present();
    RET(DD_OK, 6);
}

/* Flip(this, target, flags): the chain's memory moves one along, the back buffer's to the front */
/* EVN_STACKSIG=1 (finding where the game is): at each Flip, the return addresses on the guest stack
 * (dwords in the code that follow a CALL), logged whenever the chain changes. */
static void stack_sig(Guest* g)
{
    static int on = -1;
    if (on < 0)
        on = getenv("EVN_STACKSIG") && *getenv("EVN_STACKSIG") == '1';
    if (!on)
        return;
    uint32_t lo = rt_image_base + rt_image_text_rva, hi = lo + rt_image_text_size;
    uint32_t top = gt_self()->stack_hi, sig[48];
    int n = 0;
    for (uint32_t p = g->esp; p + 4 <= top && n < 48; p += 4)
    {
        uint32_t a = rd32(p);
        if (a < lo + 7 || a >= hi)
            continue;
        const uint8_t* c = (const uint8_t*)GUEST_PTR(a);
        if (c[-5] == 0xE8 || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) ||
            (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10))
            sig[n++] = a;
    }
    static uint32_t last[48];
    static int nlast = -1;
    if (n == nlast && !memcmp(sig, last, (size_t)n * 4))
        return;
    memcpy(last, sig, (size_t)n * 4), nlast = n;
    char buf[48 * 9 + 1], *o = buf;
    for (int i = 0; i < n; ++i)
        o += sprintf(o, " %08x", sig[i]);
    rt_log("[stack]%s\n", buf);
    o = buf;
    for (uint32_t a = 0x5914E0u; a < 0x591552u && o < buf + sizeof buf - 8; a += 2)
        o += sprintf(o, " %d", (int)(int16_t)rd16(a));
    rt_log("[keys]%s\n", buf);
}

/* the display's rate: the mode's, 60 Hz by default; EVN_HZ=<n> sets it (checking how the game
 * keeps time at other rates) */
static uint64_t hz(void)
{
    static int env = -1;
    if (env < 0)
        env = getenv("EVN_HZ") ? atoi(getenv("EVN_HZ")) : 0;
    return (uint64_t)(env > 0 ? env : g_dd.hz ? g_dd.hz : 60);
}
static uint64_t tick_ns(void) { return 1000000000ull / hz(); }

/* The vertical blank: a flip of the screen, or WaitForVerticalBlank, waits for the next tick of the
 * display's rate (the mode's, 60 Hz by default), as DirectDraw waits for the display. Without it
 * the menu and space, which draw as fast as they can, would present a thousand frames a second.
 * The guest lock is let go meanwhile, as Sleep does.
 *
 * While loading (and at the splash, in fades: shell_paced) flips don't wait, as with cnc-ddraw,
 * CE's own: only a frame per tick goes to the window, and a frame held back is shown at the next
 * pump of messages once its tick comes (flush_held). */
static void vblank(void)
{
    static uint64_t next;
    uint64_t period = tick_ns(), now = rt_monotonic_ns();
    if (!next || now > next + period) /* behind: from now on */
        next = now;
    if (next > now + 1000000)
    {
        gt_unlock();
        plat_sleep_ms((uint32_t)((next - now) / 1000000));
        gt_lock();
    }
    next += period;
}

static uint64_t g_shown_ns; /* when a frame last went to the window */
static int g_held;          /* a flipped frame not shown yet */



static void flush_held(void)
{
    if (g_held && rt_monotonic_ns() - g_shown_ns >= tick_ns())
    {
        g_held = 0;
        g_shown_ns = rt_monotonic_ns();
        present();
    }
}

static void surf_Flip(Guest* g)
{
    stack_sig(g);
    shell_flip(g);
    SELF(K_SURF, 3);
    int paced = shell_paced();
    if (is_visible(o) && paced)
        vblank();
    Obj* t = ARG(1) ? obj_of(ARG(1), K_SURF) : NULL;
    if (t)
    {
        uint32_t b = o->bits;
        o->bits = t->bits, t->bits = b;
    }
    else if (o->back)
    {
        int ring[16], n = 0;
        for (int i = idx_of(o); i && n < 16; i = g_obj[i].back)
        {
            ring[n++] = i;
            if (g_obj[i].back == idx_of(o))
                break;
        }
        uint32_t front = g_obj[ring[0]].bits;
        for (int k = 0; k + 1 < n; ++k)
            g_obj[ring[k]].bits = g_obj[ring[k + 1]].bits;
        g_obj[ring[n - 1]].bits = front;
    }
    if (is_visible(o))
    {
        if (!paced && rt_monotonic_ns() - g_shown_ns < tick_ns())
            g_held = 1;
        else
        {
            g_held = 0;
            g_shown_ns = rt_monotonic_ns();
            present();
        }
    }
    RET(DD_OK, 3);
}

/* GetAttachedSurface(this, DDSCAPS(2)*, &surface) */
static void surf_GetAttachedSurface(Guest* g)
{
    SELF(K_SURF, 3);
    uint32_t caps = rd32(ARG(1));
    if (o->back && (caps & (CAPS_BACKBUFFER | CAPS_FLIP)))
    {
        Obj* b = &g_obj[o->back];
        b->refs++;
        wr32(ARG(2), b->com[0]);
        RET(DD_OK, 3);
    }
    wr32(ARG(2), 0);
    RET(DDERR_NOTFOUND, 3);
}

/* EnumAttachedSurfaces(this, context, callback(surface, desc*, context)) */
static void surf_EnumAttachedSurfaces(Guest* g)
{
    SELF(K_SURF, 3);
    if (o->back && o->back != idx_of(o))
    {
        Obj* b = &g_obj[o->back];
        uint32_t d = gheap_alloc(124, 1);
        wr32(d, b->version == 4 ? 124 : 108);
        fill_desc(b, d, 0);
        b->refs++;
        uint32_t args[3] = { b->com[0], d, ARG(1) };
        guest_call(ARG(2), 3, args);
        gheap_free(d);
    }
    RET(DD_OK, 3);
}

static void surf_AddAttachedSurface(Guest* g)
{
    SELF(K_SURF, 2);
    Obj* s = obj_of(ARG(1), K_SURF);
    if (!s)
        RET(DDERR_INVALIDPARAMS, 2);
    s->refs++;
    rt_log("[ddraw] AddAttachedSurface %d to %d\n", idx_of(s), idx_of(o));
    if (!o->back)
        o->back = idx_of(s), s->chain = idx_of(o);
    RET(DD_OK, 2);
}

static void surf_DeleteAttachedSurface(Guest* g)
{
    SELF(K_SURF, 3);
    Obj* s = obj_of(ARG(2), K_SURF);
    if (s && o->back == idx_of(s))
    {
        o->back = 0, s->chain = 0;
        release_obj(s);
    }
    RET(DD_OK, 3);
}

/* Lock(this, rect, desc*, flags, event) */
static void surf_Lock(Guest* g)
{
    SELF(K_SURF, 5);
    uint32_t lp = o->bits;
    if (ARG(1))
    {
        GRect r = rd_rect(ARG(1));
        lp += (uint32_t)(r.t * o->pitch + r.l * ((o->bpp + 7) / 8));
    }
    fill_desc(o, ARG(2), lp);
    o->locks++;
    RET(DD_OK, 5);
}

static void surf_Unlock(Guest* g)
{
    SELF(K_SURF, 2);
    if (!o->locks)
        RET(DDERR_NOTLOCKED, 2);
    o->locks--;
    if (is_visible(o))
        present();
    RET(DD_OK, 2);
}

static void surf_GetDC(Guest* g)
{
    SELF(K_SURF, 2);
    if (!o->hdc)
    {
        uint32_t pal[256];
        int n = 0;
        if (o->bpp <= 8)
        {
            GBitmap v;
            view(o, &v);
            memcpy(pal, v.pal, sizeof pal);
            n = v.npal;
        }
        o->hdc = gdi_dc_for_memory(o->bits, o->w, o->h, o->pitch, o->bpp, o->masks, n ? pal : NULL, n);
    }
    wr32(ARG(1), o->hdc);
    RET(o->hdc ? DD_OK : DDERR_OUTOFMEMORY, 2);
}

static void surf_ReleaseDC(Guest* g)
{
    SELF(K_SURF, 2);
    if (o->hdc && o->hdc == ARG(1))
    {
        gdi_release_memory_dc(o->hdc);
        o->hdc = 0;
    }
    if (is_visible(o))
        present();
    RET(DD_OK, 2);
}

static void surf_GetSurfaceDesc(Guest* g)
{
    SELF(K_SURF, 2);
    fill_desc(o, ARG(1), 0);
    RET(DD_OK, 2);
}

static void surf_GetPixelFormat(Guest* g)
{
    SELF(K_SURF, 2);
    write_pf(ARG(1), o->bpp, o->masks);
    RET(DD_OK, 2);
}

static void surf_GetCaps(Guest* g)
{
    SELF(K_SURF, 2);
    wr32(ARG(1), o->caps);
    if (o->version == 4)
        wr32(ARG(1) + 4, 0), wr32(ARG(1) + 8, 0), wr32(ARG(1) + 12, 0);
    RET(DD_OK, 2);
}

/* SetColorKey(this, flags, DDCOLORKEY*): NULL removes it */
static void surf_SetColorKey(Guest* g)
{
    SELF(K_SURF, 3);
    uint32_t f = ARG(1), ck = ARG(2);
    uint32_t lo = ck ? rd32(ck) : 0, hi = ck ? rd32(ck + 4) : 0;
    if (!(f & 1)) /* not DDCKEY_COLORSPACE: one color */
        hi = lo;
    if (f & CKEY_SRCBLT)
        o->ck_src = ck != 0, o->ck_src_lo = lo, o->ck_src_hi = hi;
    if (f & CKEY_DESTBLT)
        o->ck_dst = ck != 0, o->ck_dst_lo = lo, o->ck_dst_hi = hi;
    RET(DD_OK, 3);
}

static void surf_GetColorKey(Guest* g)
{
    SELF(K_SURF, 3);
    if ((ARG(1) & CKEY_SRCBLT) && o->ck_src)
    {
        wr32(ARG(2), o->ck_src_lo), wr32(ARG(2) + 4, o->ck_src_hi);
        RET(DD_OK, 3);
    }
    if ((ARG(1) & CKEY_DESTBLT) && o->ck_dst)
    {
        wr32(ARG(2), o->ck_dst_lo), wr32(ARG(2) + 4, o->ck_dst_hi);
        RET(DD_OK, 3);
    }
    RET(DDERR_NOCOLORKEY, 3);
}

static void surf_SetPalette(Guest* g)
{
    SELF(K_SURF, 2);
    Obj* p = ARG(1) ? obj_of(ARG(1), K_PAL) : NULL;
    if (p)
        p->refs++;
    if (o->pal)
        release_obj(&g_obj[o->pal]);
    o->pal = idx_of(p);
    if (is_visible(o) && o->bpp == 8)
        present();
    RET(DD_OK, 2);
}

static void surf_GetPalette(Guest* g)
{
    SELF(K_SURF, 2);
    if (!o->pal)
        RET(DDERR_NOPALETTEATTACHED, 2);
    g_obj[o->pal].refs++;
    wr32(ARG(1), g_obj[o->pal].com[0]);
    RET(DD_OK, 2);
}

static void surf_SetClipper(Guest* g)
{
    SELF(K_SURF, 2);
    Obj* c = ARG(1) ? obj_of(ARG(1), K_CLIP) : NULL;
    if (c)
        c->refs++;
    if (o->clip)
        release_obj(&g_obj[o->clip]);
    o->clip = idx_of(c);
    RET(DD_OK, 2);
}

static void surf_GetClipper(Guest* g)
{
    SELF(K_SURF, 2);
    if (!o->clip)
        RET(DDERR_NOCLIPPERATTACHED, 2);
    g_obj[o->clip].refs++;
    wr32(ARG(1), g_obj[o->clip].com[0]);
    RET(DD_OK, 2);
}

static void surf_ok1(Guest* g) { RET(DD_OK, 1); }  /* IsLost, Restore */
static void surf_ok2(Guest* g) { RET(DD_OK, 2); }  /* GetBltStatus, GetFlipStatus, PageLock, PageUnlock */

static void surf_GetDDInterface(Guest* g)
{
    SELF(K_SURF, 2);
    for (int i = 1; i < MAX_OBJ; ++i)
        if (g_obj[i].kind == K_DD)
        {
            g_obj[i].refs++;
            wr32(ARG(1), g_obj[i].com[0]);
            RET(DD_OK, 2);
        }
    RET(DDERR_INVALIDPARAMS, 2);
}

/* --- IUnknown ----------------------------------------------------------------------------------- */
typedef struct IID
{
    uint32_t d1;
    uint16_t d2, d3;
    uint8_t d4[8];
} IID;

static const IID IID_IUnknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const IID IID_DD[3] = {
    { 0x6C14DB80, 0xA733, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } },
    { 0xB3A6F3E0, 0x2B43, 0x11CF, { 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 } },
    { 0x9C59509A, 0x39BD, 0x11D1, { 0x8C, 0x4A, 0x00, 0xC0, 0x4F, 0xD9, 0x30, 0xC5 } },
};
static const IID IID_SURF[5] = {
    { 0x6C14DB81, 0xA733, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } },
    { 0x57805885, 0x6EEC, 0x11CF, { 0x94, 0x41, 0xA8, 0x23, 0x03, 0xC1, 0x0E, 0x27 } },
    { 0xDA044E00, 0x69B2, 0x11D0, { 0xA1, 0xD5, 0x00, 0xAA, 0x00, 0xB8, 0xDF, 0xBB } },
    { 0x0B2B8630, 0xAD35, 0x11D0, { 0x8E, 0xA6, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B } },
    { 0x06675A80, 0x3B9B, 0x11D2, { 0xB9, 0x2F, 0x00, 0x60, 0x97, 0x97, 0xEA, 0x5B } },
};

static int iid_is(uint32_t riid, const IID* id)
{
    return rd32(riid) == id->d1 && rd16(riid + 4) == id->d2 && rd16(riid + 6) == id->d3 && !memcmp(GUEST_PTR(riid + 8), id->d4, 8);
}

static void log_iid(const char* who, uint32_t riid)
{
    const unsigned char* b = GUEST_PTR(riid + 8);
    rt_log("[ddraw] %s::QueryInterface {%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}: no such interface\n", who, rd32(riid),
        rd16(riid + 4), rd16(riid + 6), b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
}

static void any_AddRef(Guest* g)
{
    uint32_t i = rd32(ARG(0) + 4);
    if (i && i < MAX_OBJ && g_obj[i].kind != K_FREE)
        RET(++g_obj[i].refs, 1);
    RET(0, 1);
}

static void any_Release(Guest* g)
{
    uint32_t i = rd32(ARG(0) + 4);
    if (!i || i >= MAX_OBJ || g_obj[i].kind == K_FREE)
        RET(0, 1);
    uint32_t left = g_obj[i].refs - 1;
    release_obj(&g_obj[i]);
    RET(left, 1);
}

static void surf_QueryInterface(Guest* g)
{
    SELF(K_SURF, 3);
    for (int k = 0; k < 5; ++k)
        if (iid_is(ARG(1), &IID_SURF[k]) || iid_is(ARG(1), &IID_IUnknown))
        {
            o->refs++;
            wr32(ARG(2), ARG(0));
            RET(DD_OK, 3);
        }
    log_iid("IDirectDrawSurface", ARG(1));
    wr32(ARG(2), 0);
    RET(E_NOINTERFACE, 3);
}

static void plain_QueryInterface(Guest* g)
{
    if (iid_is(ARG(1), &IID_IUnknown))
    {
        uint32_t i = rd32(ARG(0) + 4);
        g_obj[i].refs++;
        wr32(ARG(2), ARG(0));
        RET(DD_OK, 3);
    }
    log_iid("IDirectDrawPalette/Clipper", ARG(1));
    wr32(ARG(2), 0);
    RET(E_NOINTERFACE, 3);
}

/* --- palettes ----------------------------------------------------------------------------------- */
static int pal_count(uint32_t caps)
{
    return (caps & 0x4) ? 256 : (caps & 0x2) ? 16 : (caps & 0x1) ? 4 : (caps & 0x100) ? 2 : 256; /* 8BIT, 4BIT, 2BIT, 1BIT */
}

/* GetEntries / SetEntries(this, flags, start, count, PALETTEENTRY*) */
static void pal_GetEntries(Guest* g)
{
    SELF(K_PAL, 5);
    for (uint32_t i = 0; i < ARG(3) && ARG(2) + i < 256; ++i)
        wr32(ARG(4) + 4 * i, o->entries[ARG(2) + i]);
    RET(DD_OK, 5);
}

static void pal_SetEntries(Guest* g)
{
    SELF(K_PAL, 5);
    for (uint32_t i = 0; i < ARG(3) && ARG(2) + i < 256; ++i)
        o->entries[ARG(2) + i] = rd32(ARG(4) + 4 * i);
    if (g_dd.primary && g_obj[g_dd.primary].pal == idx_of(o) && g_obj[g_dd.primary].bpp == 8)
        present();
    RET(DD_OK, 5);
}

static void pal_GetCaps(Guest* g)
{
    SELF(K_PAL, 2);
    wr32(ARG(1), o->pal_caps);
    RET(DD_OK, 2);
}

/* --- clippers ----------------------------------------------------------------------------------- */
static void clip_SetHWnd(Guest* g)
{
    SELF(K_CLIP, 3);
    o->hwnd = ARG(2);
    RET(DD_OK, 3);
}

static void clip_GetHWnd(Guest* g)
{
    SELF(K_CLIP, 2);
    wr32(ARG(1), o->hwnd);
    RET(DD_OK, 2);
}

/* GetClipList(this, rect, RGNDATA*, &size): the window's client rectangle on the screen */
static void clip_GetClipList(Guest* g)
{
    SELF(K_CLIP, 4);
    uint32_t need = 32 + 16;
    if (!ARG(2))
    {
        wr32(ARG(3), need);
        RET(DD_OK, 4);
    }
    int32_t x = 0, y = 0;
    uint32_t w = 0, h = 0;
    user32_client_origin(o->hwnd, &x, &y);
    user32_client_size(o->hwnd, &w, &h);
    GRect r = { x, y, x + (int32_t)w, y + (int32_t)h };
    if (ARG(1))
        r = isect(r, rd_rect(ARG(1)));
    uint32_t d = ARG(2);
    wr32(d, 32), wr32(d + 4, 1), wr32(d + 8, 1), wr32(d + 12, 16);
    for (int k = 0; k < 2; ++k)
        wr32(d + 16 + 16 * (uint32_t)k, (uint32_t)r.l), wr32(d + 20 + 16 * (uint32_t)k, (uint32_t)r.t),
            wr32(d + 24 + 16 * (uint32_t)k, (uint32_t)r.r), wr32(d + 28 + 16 * (uint32_t)k, (uint32_t)r.b);
    RET(DD_OK, 4);
}

static void clip_IsClipListChanged(Guest* g)
{
    SELF(K_CLIP, 2);
    wr32(ARG(1), 0);
    RET(DD_OK, 2);
}

static void clip_SetClipList(Guest* g)
{
    SELF(K_CLIP, 3);
    rt_log("[ddraw] Clipper::SetClipList: kept to the window\n");
    RET(DD_OK, 3);
}

/* --- IDirectDraw -------------------------------------------------------------------------------- */
static void dd_QueryInterface(Guest* g)
{
    SELF(K_DD, 3);
    for (int k = 0; k < 3; ++k)
        if (iid_is(ARG(1), &IID_DD[k]) || (k == 0 && iid_is(ARG(1), &IID_IUnknown)))
        {
            if (!o->com[k])
                o->com[k] = make_com(g_dd.vt_dd[k], idx_of(o), k == 0 ? 1 : k == 1 ? 2 : 4);
            o->refs++;
            wr32(ARG(2), o->com[k]);
            RET(DD_OK, 3);
        }
    log_iid("IDirectDraw", ARG(1));
    wr32(ARG(2), 0);
    RET(E_NOINTERFACE, 3);
}

/* SetCooperativeLevel(this, hwnd, flags) */
static void dd_SetCooperativeLevel(Guest* g)
{
    SELF(K_DD, 3);
    g_dd.hwnd = ARG(1);
    g_dd.exclusive = (ARG(2) & 1) != 0;
    rt_log("[ddraw] SetCooperativeLevel(%08x, %x): %s\n", ARG(1), ARG(2), g_dd.exclusive ? "full screen" : "a window");
    RET(DD_OK, 3);
}

/* SetDisplayMode(this, w, h, bpp) in IDirectDraw; (this, w, h, bpp, refresh, flags) after */
static void dd_SetDisplayMode(Guest* g)
{
    int v = com_version(ARG(0));
    int nargs = v == 1 ? 4 : 6;
    SELF(K_DD, nargs);
    int32_t bpp = (int32_t)ARG(3);
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)
        RET(DDERR_INVALIDPARAMS, nargs);
    g_dd.mode_set = 1;
    g_dd.w = (int32_t)ARG(1), g_dd.h = (int32_t)ARG(2), g_dd.bpp = bpp, g_dd.hz = v == 1 ? 60 : ARG(4);
    gdi_set_screen_bpp(bpp);
    rt_log("[ddraw] SetDisplayMode %d x %d x %d\n", g_dd.w, g_dd.h, bpp);
    RET(DD_OK, nargs);
}

static void dd_RestoreDisplayMode(Guest* g)
{
    g_dd.mode_set = 0;
    gdi_set_screen_bpp(32);
    RET(DD_OK, 1);
}

static void dd_GetDisplayMode(Guest* g)
{
    SELF(K_DD, 2);
    int32_t w, h, bpp;
    uint32_t hz, d = ARG(1), m[3];
    display(&w, &h, &bpp, &hz);
    masks_for(bpp, m);
    uint32_t size = rd32(d) == 124 ? 124 : 108;
    memset(GUEST_PTR(d), 0, size);
    wr32(d, size), wr32(d + 4, SD_HEIGHT | SD_WIDTH | SD_PITCH | SD_PIXELFORMAT | SD_REFRESHRATE);
    wr32(d + 8, (uint32_t)h), wr32(d + 12, (uint32_t)w), wr32(d + 16, (uint32_t)(w * bpp / 8)), wr32(d + 24, hz);
    write_pf(d + 72, bpp, m);
    RET(DD_OK, 2);
}

/* CreateSurface(this, desc*, &surface, outer) */
static void dd_CreateSurface(Guest* g)
{
    SELF(K_DD, 4);
    uint32_t d = ARG(1);
    int version = com_version(ARG(0)) == 4 ? 4 : 1;
    uint32_t flags = rd32(d + 4), caps = (flags & SD_CAPS) ? rd32(d + 104) : CAPS_OFFSCREENPLAIN;
    int32_t dw, dh, dbpp;
    uint32_t hz, m[3];
    display(&dw, &dh, &dbpp, &hz);
    masks_for(dbpp, m);
    int32_t w = dw, h = dh, bpp = dbpp;
    if (!(caps & CAPS_PRIMARYSURFACE))
    {
        if (!(flags & SD_WIDTH) || !(flags & SD_HEIGHT))
            RET(DDERR_INVALIDPARAMS, 4);
        w = (int32_t)rd32(d + 12), h = (int32_t)rd32(d + 8);
        if (flags & SD_PIXELFORMAT)
        {
            uint32_t pf = d + 72, pff = rd32(pf + 4);
            if (pff & PF_PALETTEINDEXED8)
                bpp = 8, m[0] = m[1] = m[2] = 0;
            else if (pff & PF_RGB)
                bpp = (int32_t)rd32(pf + 12), m[0] = rd32(pf + 16), m[1] = rd32(pf + 20), m[2] = rd32(pf + 24);
        }
    }
    if (!(caps & (CAPS_SYSTEMMEMORY | CAPS_VIDEOMEMORY)))
        caps |= CAPS_VIDEOMEMORY | CAPS_LOCALVIDMEM;
    if (caps & CAPS_PRIMARYSURFACE)
        caps |= CAPS_VISIBLE | ((caps & CAPS_FLIP) ? CAPS_FRONTBUFFER : 0);
    int i = new_surface(version, w, h, bpp, m, caps);
    if (!i)
        RET(DDERR_OUTOFMEMORY, 4);
    Obj* s = &g_obj[i];
    if ((flags & SD_LPSURFACE) && rd32(d + 36)) /* the caller's memory */
    {
        gheap_free(s->bits);
        s->bits = rd32(d + 36), s->own_bits = 0;
        if (flags & SD_PITCH)
            s->pitch = (int32_t)rd32(d + 16);
    }
    if (flags & SD_CKSRCBLT)
        s->ck_src = 1, s->ck_src_lo = rd32(d + 64), s->ck_src_hi = rd32(d + 68);
    if (flags & SD_CKDESTBLT)
        s->ck_dst = 1, s->ck_dst_lo = rd32(d + 48), s->ck_dst_hi = rd32(d + 52);
    if ((caps & CAPS_FLIP) && (flags & SD_BACKBUFFERCOUNT))
    {
        int n = (int)rd32(d + 20), prev = i;
        for (int k = 0; k < n && k < 3; ++k)
        {
            uint32_t bcaps = (caps & ~(CAPS_PRIMARYSURFACE | CAPS_VISIBLE | CAPS_FRONTBUFFER)) | (k == 0 ? CAPS_BACKBUFFER : 0);
            int b = new_surface(version, w, h, bpp, m, bcaps);
            if (!b)
                break;
            g_obj[b].chain = i;
            g_obj[prev].back = b;
            prev = b;
        }
    }
    if (caps & CAPS_PRIMARYSURFACE)
        g_dd.primary = i;
    rt_log("[ddraw] CreateSurface #%d: %d x %d x %d, caps %x%s\n", i, w, h, bpp, caps,
        s->back ? " (with a flip chain)" : "");
    wr32(ARG(2), s->com[0]);
    RET(DD_OK, 4);
}

/* CreatePalette(this, flags, PALETTEENTRY*, &palette, outer) */
static void dd_CreatePalette(Guest* g)
{
    SELF(K_DD, 5);
    int i = new_obj(K_PAL);
    if (!i)
        RET(DDERR_OUTOFMEMORY, 5);
    Obj* p = &g_obj[i];
    p->pal_caps = ARG(1);
    p->nentries = pal_count(ARG(1));
    if (ARG(2))
        for (int k = 0; k < p->nentries; ++k)
            p->entries[k] = rd32(ARG(2) + 4 * (uint32_t)k);
    p->com[0] = make_com(g_dd.vt_pal, i, 1);
    wr32(ARG(3), p->com[0]);
    RET(DD_OK, 5);
}

/* CreateClipper(this, flags, &clipper, outer) */
static void dd_CreateClipper(Guest* g)
{
    SELF(K_DD, 4);
    int i = new_obj(K_CLIP);
    if (!i)
        RET(DDERR_OUTOFMEMORY, 4);
    g_obj[i].com[0] = make_com(g_dd.vt_clip, i, 1);
    wr32(ARG(2), g_obj[i].com[0]);
    RET(DD_OK, 4);
}

/* EnumDisplayModes(this, flags, desc*, context, callback(desc*, context)) */
static void dd_EnumDisplayModes(Guest* g)
{
    SELF(K_DD, 5);
    static const int32_t sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 720 }, { 1280, 800 },
                                        { 1280, 960 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 }, { 1600, 1200 },
                                        { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 } };
    static const int bpps[3] = { 8, 16, 32 };
    int version = com_version(ARG(0)) == 4 ? 4 : 1;
    uint32_t want = ARG(2), wflags = want ? rd32(want + 4) : 0;
    uint32_t d = gheap_alloc(124, 1);
    uint32_t ret = 1;
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0] && ret; ++k)
        for (int b = 0; b < 3 && ret; ++b)
        {
            if ((wflags & SD_WIDTH) && rd32(want + 12) != (uint32_t)sizes[k][0])
                continue;
            if ((wflags & SD_HEIGHT) && rd32(want + 8) != (uint32_t)sizes[k][1])
                continue;
            if ((wflags & SD_PIXELFORMAT) && rd32(want + 72 + 12) != (uint32_t)bpps[b])
                continue;
            uint32_t m[3];
            masks_for(bpps[b], m);
            uint32_t size = version == 4 ? 124 : 108;
            memset(GUEST_PTR(d), 0, size);
            wr32(d, size), wr32(d + 4, SD_HEIGHT | SD_WIDTH | SD_PITCH | SD_PIXELFORMAT | SD_REFRESHRATE);
            wr32(d + 8, (uint32_t)sizes[k][1]), wr32(d + 12, (uint32_t)sizes[k][0]);
            wr32(d + 16, (uint32_t)(sizes[k][0] * bpps[b] / 8)), wr32(d + 24, 60);
            write_pf(d + 72, bpps[b], m);
            uint32_t args[2] = { d, ARG(3) };
            ret = guest_call(ARG(4), 2, args);
        }
    gheap_free(d);
    RET(DD_OK, 5);
}

/* GetCaps(this, driver caps*, emulation caps*): DDCAPS, as large as its dwSize */
static void dd_GetCaps(Guest* g)
{
    SELF(K_DD, 3);
    for (int k = 1; k <= 2; ++k)
    {
        uint32_t c = ARG(k);
        if (!c)
            continue;
        uint32_t size = rd32(c);
        if (size < 64 || size > 1024)
            size = 316;
        memset(GUEST_PTR(c + 4), 0, size - 4);
        wr32(c + 4, 0x40u | 0x200u | 0x8000u | 0x400000u | 0x4000000u); /* BLT, BLTSTRETCH, PALETTE, COLORKEY, BLTCOLORFILL */
        wr32(c + 12, 0x200u);                                            /* CKEYCAPS_SRCBLT */
        wr32(c + 24, 0x4u | 0x40u);                                      /* PALCAPS 8BIT, ALLOW256 */
        wr32(c + 60, 256u << 20), wr32(c + 64, 240u << 20);              /* video memory, total and free */
    }
    RET(DD_OK, 3);
}

static void dd_GetMonitorFrequency(Guest* g)
{
    SELF(K_DD, 2);
    int32_t w, h, bpp;
    uint32_t hz;
    display(&w, &h, &bpp, &hz);
    wr32(ARG(1), hz);
    RET(DD_OK, 2);
}

static void dd_GetVerticalBlankStatus(Guest* g)
{
    SELF(K_DD, 2);
    wr32(ARG(1), 1);
    RET(DD_OK, 2);
}

static void dd_GetScanLine(Guest* g)
{
    SELF(K_DD, 2);
    wr32(ARG(1), 0);
    RET(DD_OK, 2);
}

static void dd_WaitForVerticalBlank(Guest* g)
{
    vblank();
    RET(DD_OK, 3);
}
static void dd_ok1(Guest* g) { RET(DD_OK, 1); } /* Compact, FlipToGDISurface, RestoreAllSurfaces, TestCooperativeLevel */

static void dd_GetFourCCCodes(Guest* g)
{
    SELF(K_DD, 3);
    wr32(ARG(1), 0);
    RET(DD_OK, 3);
}

static void dd_GetGDISurface(Guest* g)
{
    SELF(K_DD, 2);
    if (!g_dd.primary)
        RET(DDERR_NOTFOUND, 2);
    g_obj[g_dd.primary].refs++;
    wr32(ARG(1), g_obj[g_dd.primary].com[0]);
    RET(DD_OK, 2);
}

/* GetAvailableVidMem(this, caps*, &total, &free) */
static void dd_GetAvailableVidMem(Guest* g)
{
    SELF(K_DD, 4);
    if (ARG(2))
        wr32(ARG(2), 256u << 20);
    if (ARG(3))
        wr32(ARG(3), 240u << 20);
    RET(DD_OK, 4);
}

/* GetDeviceIdentifier(this, DDDEVICEIDENTIFIER*, flags) */
static void dd_GetDeviceIdentifier(Guest* g)
{
    SELF(K_DD, 3);
    memset(GUEST_PTR(ARG(1)), 0, 1064);
    strcpy((char*)GUEST_PTR(ARG(1)), "display");
    strcpy((char*)GUEST_PTR(ARG(1) + 512), "EV Nova software display");
    RET(DD_OK, 3);
}

/* --- the exports -------------------------------------------------------------------------------- */
static void build_vtables(void);

/* DirectDrawCreate(GUID*, &dd, outer) */
static void sh_DirectDrawCreate(Guest* g)
{
    build_vtables();
    int i = new_obj(K_DD);
    if (!i)
        RET(DDERR_OUTOFMEMORY, 3);
    g_obj[i].com[0] = make_com(g_dd.vt_dd[0], i, 1);
    wr32(ARG(1), g_obj[i].com[0]);
    rt_log("[ddraw] DirectDrawCreate\n");
    RET(DD_OK, 3);
}

static void enum_strings(void)
{
    if (!g_dd.str_desc)
        g_dd.str_desc = gheap_strdup("Primary Display Driver"), g_dd.str_name = gheap_strdup("display");
}

/* DirectDrawEnumerateA(callback(GUID*, description, name, context), context) */
static void sh_DirectDrawEnumerateA(Guest* g)
{
    enum_strings();
    uint32_t args[4] = { 0, g_dd.str_desc, g_dd.str_name, ARG(1) };
    guest_call(ARG(0), 4, args);
    RET(DD_OK, 2);
}

/* DirectDrawEnumerateExA(callback(GUID*, description, name, context, monitor), context, flags) */
static void sh_DirectDrawEnumerateExA(Guest* g)
{
    enum_strings();
    uint32_t args[5] = { 0, g_dd.str_desc, g_dd.str_name, ARG(1), 0 };
    guest_call(ARG(0), 5, args);
    RET(DD_OK, 3);
}

/* the method names, in vtable order */
static const char* const DD_METHODS[] = { "QueryInterface", "AddRef", "Release", "Compact", "CreateClipper", "CreatePalette",
                                          "CreateSurface", "DuplicateSurface", "EnumDisplayModes", "EnumSurfaces",
                                          "FlipToGDISurface", "GetCaps", "GetDisplayMode", "GetFourCCCodes", "GetGDISurface",
                                          "GetMonitorFrequency", "GetScanLine", "GetVerticalBlankStatus", "Initialize",
                                          "RestoreDisplayMode", "SetCooperativeLevel", "SetDisplayMode", "WaitForVerticalBlank",
                                          /* IDirectDraw2 */ "GetAvailableVidMem",
                                          /* IDirectDraw4 */ "GetSurfaceFromDC", "RestoreAllSurfaces", "TestCooperativeLevel",
                                          "GetDeviceIdentifier", NULL };
static const int DD_COUNT[3] = { 23, 24, 28 };
static const char* const SURF_METHODS[] = { "QueryInterface", "AddRef", "Release", "AddAttachedSurface", "AddOverlayDirtyRect",
                                            "Blt", "BltBatch", "BltFast", "DeleteAttachedSurface", "EnumAttachedSurfaces",
                                            "EnumOverlayZOrders", "Flip", "GetAttachedSurface", "GetBltStatus", "GetCaps",
                                            "GetClipper", "GetColorKey", "GetDC", "GetFlipStatus", "GetOverlayPosition",
                                            "GetPalette", "GetPixelFormat", "GetSurfaceDesc", "Initialize", "IsLost", "Lock",
                                            "ReleaseDC", "Restore", "SetClipper", "SetColorKey", "SetOverlayPosition", "SetPalette",
                                            "Unlock", "UpdateOverlay", "UpdateOverlayDisplay", "UpdateOverlayZOrder",
                                            "GetDDInterface", "PageLock", "PageUnlock", "SetSurfaceDesc", "SetPrivateData",
                                            "GetPrivateData", "FreePrivateData", "GetUniquenessValue", "ChangeUniquenessValue",
                                            NULL };
static const char* const PAL_METHODS[] = { "QueryInterface", "AddRef", "Release", "GetCaps", "GetEntries", "Initialize",
                                           "SetEntries", NULL };
static const char* const CLIP_METHODS[] = { "QueryInterface", "AddRef", "Release", "GetClipList", "GetHWnd", "Initialize",
                                            "IsClipListChanged", "SetClipList", "SetHWnd", NULL };

typedef struct Impl
{
    const char* name;
    Shim fn;
} Impl;

static const Impl DD_IMPL[] = {
    { "QueryInterface", dd_QueryInterface }, { "AddRef", any_AddRef }, { "Release", any_Release }, { "Compact", dd_ok1 },
    { "CreateClipper", dd_CreateClipper }, { "CreatePalette", dd_CreatePalette }, { "CreateSurface", dd_CreateSurface },
    { "EnumDisplayModes", dd_EnumDisplayModes }, { "FlipToGDISurface", dd_ok1 }, { "GetCaps", dd_GetCaps },
    { "GetDisplayMode", dd_GetDisplayMode }, { "GetFourCCCodes", dd_GetFourCCCodes }, { "GetGDISurface", dd_GetGDISurface },
    { "GetMonitorFrequency", dd_GetMonitorFrequency }, { "GetScanLine", dd_GetScanLine },
    { "GetVerticalBlankStatus", dd_GetVerticalBlankStatus }, { "RestoreDisplayMode", dd_RestoreDisplayMode },
    { "SetCooperativeLevel", dd_SetCooperativeLevel }, { "SetDisplayMode", dd_SetDisplayMode },
    { "WaitForVerticalBlank", dd_WaitForVerticalBlank }, { "GetAvailableVidMem", dd_GetAvailableVidMem },
    { "RestoreAllSurfaces", dd_ok1 }, { "TestCooperativeLevel", dd_ok1 }, { "GetDeviceIdentifier", dd_GetDeviceIdentifier },
    { NULL, NULL },
};
static const Impl SURF_IMPL[] = {
    { "QueryInterface", surf_QueryInterface }, { "AddRef", any_AddRef }, { "Release", any_Release },
    { "AddAttachedSurface", surf_AddAttachedSurface }, { "Blt", surf_Blt }, { "BltFast", surf_BltFast },
    { "DeleteAttachedSurface", surf_DeleteAttachedSurface }, { "EnumAttachedSurfaces", surf_EnumAttachedSurfaces },
    { "Flip", surf_Flip }, { "GetAttachedSurface", surf_GetAttachedSurface }, { "GetBltStatus", surf_ok2 },
    { "GetCaps", surf_GetCaps }, { "GetClipper", surf_GetClipper }, { "GetColorKey", surf_GetColorKey }, { "GetDC", surf_GetDC },
    { "GetFlipStatus", surf_ok2 }, { "GetPalette", surf_GetPalette }, { "GetPixelFormat", surf_GetPixelFormat },
    { "GetSurfaceDesc", surf_GetSurfaceDesc }, { "IsLost", surf_ok1 }, { "Lock", surf_Lock }, { "ReleaseDC", surf_ReleaseDC },
    { "Restore", surf_ok1 }, { "SetClipper", surf_SetClipper }, { "SetColorKey", surf_SetColorKey },
    { "SetPalette", surf_SetPalette }, { "Unlock", surf_Unlock }, { "GetDDInterface", surf_GetDDInterface },
    { "PageLock", surf_ok2 }, { "PageUnlock", surf_ok2 }, { NULL, NULL },
};
static const Impl PAL_IMPL[] = {
    { "QueryInterface", plain_QueryInterface }, { "AddRef", any_AddRef }, { "Release", any_Release },
    { "GetCaps", pal_GetCaps }, { "GetEntries", pal_GetEntries }, { "SetEntries", pal_SetEntries }, { NULL, NULL },
};
static const Impl CLIP_IMPL[] = {
    { "QueryInterface", plain_QueryInterface }, { "AddRef", any_AddRef }, { "Release", any_Release },
    { "GetClipList", clip_GetClipList }, { "GetHWnd", clip_GetHWnd }, { "IsClipListChanged", clip_IsClipListChanged },
    { "SetClipList", clip_SetClipList }, { "SetHWnd", clip_SetHWnd }, { NULL, NULL },
};

/* the shims for "Iface::Method" of every implemented method (registered at init: a thunk resolves
 * its shim when it is made, at the first vtable) */
static void register_iface(const char* iface, const char* const* names, int count, const Impl* impl)
{
    ShimDef* defs = (ShimDef*)calloc((size_t)count + 1, sizeof *defs);
    int n = 0;
    for (int i = 0; i < count && names[i]; ++i)
        for (const Impl* m = impl; m->name; ++m)
            if (!strcmp(m->name, names[i]))
            {
                char full[96];
                snprintf(full, sizeof full, "%s::%s", iface, names[i]);
                defs[n].dll = "ddraw.dll", defs[n].name = strdup(full), defs[n].fn = m->fn;
                ++n;
                break;
            }
    thunk_register(defs);
}

static uint32_t make_vtbl(const char* iface, const char* const* names, int count)
{
    uint32_t v = gheap_alloc(4 * (uint32_t)count, 1);
    char full[96];
    for (int i = 0; i < count; ++i)
    {
        snprintf(full, sizeof full, "%s::%s", iface, names[i]);
        wr32(v + 4 * (uint32_t)i, thunk_for("ddraw.dll", full));
    }
    return v;
}

static int count_of(const char* const* names)
{
    int n = 0;
    while (names[n])
        ++n;
    return n;
}

static const char* const DD_IFACE[3] = { "IDirectDraw", "IDirectDraw2", "IDirectDraw4" };

static void build_vtables(void)
{
    if (g_dd.vt_surf)
        return;
    for (int k = 0; k < 3; ++k)
        g_dd.vt_dd[k] = make_vtbl(DD_IFACE[k], DD_METHODS, DD_COUNT[k]);
    g_dd.vt_surf = make_vtbl("IDirectDrawSurface", SURF_METHODS, count_of(SURF_METHODS));
    g_dd.vt_pal = make_vtbl("IDirectDrawPalette", PAL_METHODS, count_of(PAL_METHODS));
    g_dd.vt_clip = make_vtbl("IDirectDrawClipper", CLIP_METHODS, count_of(CLIP_METHODS));
}

static const ShimDef DDRAW[] = {
    { "ddraw.dll", "DirectDrawCreate", sh_DirectDrawCreate },
    { "ddraw.dll", "DirectDrawEnumerateA", sh_DirectDrawEnumerateA },
    { "ddraw.dll", "DirectDrawEnumerate", sh_DirectDrawEnumerateA },
    { "ddraw.dll", "DirectDrawEnumerateExA", sh_DirectDrawEnumerateExA },
    { NULL, NULL, NULL },
};

void ddraw_init(void)
{
    g_obj = (Obj*)calloc(MAX_OBJ, sizeof *g_obj);
    thunk_register(DDRAW);
    user32_pump_hook = flush_held;
    for (int k = 0; k < 3; ++k)
        register_iface(DD_IFACE[k], DD_METHODS, DD_COUNT[k], DD_IMPL);
    register_iface("IDirectDrawSurface", SURF_METHODS, count_of(SURF_METHODS), SURF_IMPL);
    register_iface("IDirectDrawPalette", PAL_METHODS, count_of(PAL_METHODS), PAL_IMPL);
    register_iface("IDirectDrawClipper", CLIP_METHODS, count_of(CLIP_METHODS), CLIP_IMPL);
}
