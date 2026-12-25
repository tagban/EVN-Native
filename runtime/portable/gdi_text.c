/* GDI text (gdi.h), drawn with stb_truetype in the face fonts.c finds for the name the game asks for.
 *
 * Text is Unicode inside (UTF-16 code units): the A calls' strings are the ANSI code page (cp1252),
 * except two DrawTextA calls of the game's own text, which are Mac Roman (mac_text); DrawTextW's
 * come as they are (CE turns the game's Mac Roman text into them, so pi and the other Mac
 * characters 1252 lacks show). Each character's glyph is rendered once per size and kept.
 * Advances are whole pixels and there is no kerning, as with GDI's TextOut. Antialiased unless the
 * font asks for NONANTIALIASED_QUALITY; bold and italic are synthesized (one more pixel, a shear). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fonts.h"
#include "gdi.h"
#include "gthread.h"
#include "gwin.h"
#include "k32.h"
#include "plat.h"
#include "thunk.h"

typedef struct GGlyph
{
    int done;
    int w, h, xoff, yoff, adv;
    unsigned char* bm; /* coverage, w x h */
} GGlyph;

/* one face at one size and style: its metrics and rendered glyphs, shared by the fonts that use it */
typedef struct GSize
{
    GFace* face;
    int em, cell; /* what it was asked for: an em size (cell 0), or a cell height */
    int bold, aa;
    float scale;
    int ascent, descent, ext_lead, avg, maxw;
    GGlyph g[256];  /* U+0000..U+00FF */
    struct More* more; /* the rest, as they come */
    struct GSize* next;
} GSize;

typedef struct More
{
    uint16_t cp;
    GGlyph g;
    struct More* next;
} More;

static GSize* g_sizes;

struct GFont
{
    GSize* sz;
    int weight, italic, underline, strike;
};

static GFont g_default;

/* cp1252's 0x80..0x9F */
static const uint16_t CP1252[32] = { 0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                     0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                     0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178 };

/* lfHeight: < 0 an em size, > 0 a cell height (ascent + descent), 0 the default */
static GSize* size_for(GFace* face, int32_t height, int bold, int aa)
{
    int em = height < 0 ? -height : height == 0 ? 12 : 0, cell = height > 0 ? height : 0;
    for (GSize* z = g_sizes; z; z = z->next)
        if (z->face == face && z->em == em && z->cell == cell && z->bold == bold && z->aa == aa)
            return z;
    GSize* z = (GSize*)calloc(1, sizeof *z);
    z->face = face, z->em = em, z->cell = cell, z->bold = bold, z->aa = aa;
    int a, d, gap;
    z->scale = em ? stbtt_ScaleForMappingEmToPixels(&face->info, (float)em) : stbtt_ScaleForPixelHeight(&face->info, (float)cell);
    stbtt_GetFontVMetrics(&face->info, &a, &d, &gap);
    z->ascent = (int)ceilf(a * z->scale - 0.25f);
    z->descent = (int)ceilf(-d * z->scale - 0.25f);
    z->ext_lead = (int)(gap * z->scale + 0.5f);
    z->avg = face->avg_units ? (int)(face->avg_units * z->scale + 0.5f) : 0;
    z->maxw = (int)(face->max_units * z->scale + 0.5f) + bold;
    if (!z->avg)
        z->avg = (z->ascent + z->descent) / 2;
    z->next = g_sizes;
    g_sizes = z;
    return z;
}

/* a cp1252 byte as Unicode */
static uint16_t from_1252(unsigned char c) { return c >= 0x80 && c < 0xA0 ? CP1252[c - 0x80] : c; }

/* n cp1252 bytes as Unicode, malloc'd */
static uint16_t* widen(const char* s, int n)
{
    uint16_t* w = (uint16_t*)malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; ++i)
        w[i] = from_1252((unsigned char)s[i]);
    return w;
}

/* The game's own text is Mac Roman. CE converts it in its dialog text routine (the DrawTextA calls
 * at 0x4BC943 and 0x4BC964 became DrawTextW); the routine's other two DrawTextA calls still pass
 * the Mac bytes as they are: 0x4BCB9B draws button titles and the target's ship and class names,
 * 0x4BCD0A measures a dialog's text before it's drawn. Their text is decoded as Mac Roman too, so
 * a name's accents show and the measure fits what's drawn. (By the return addresses.) */
static int mac_text(uint32_t from) { return from == 0x004bcb9bu || from == 0x004bcd0au; }

static uint16_t* widen_mac(const char* s, int n)
{
    uint16_t* w = (uint16_t*)malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; ++i)
        w[i] = k32_mac_char((uint8_t)s[i]);
    return w;
}

static GGlyph* glyph(GSize* z, uint16_t cp)
{
    GGlyph* g;
    if (cp < 0x100)
        g = &z->g[cp];
    else
    {
        More* m = z->more;
        while (m && m->cp != cp)
            m = m->next;
        if (!m)
        {
            m = (More*)calloc(1, sizeof *m);
            m->cp = cp, m->next = z->more;
            z->more = m;
        }
        g = &m->g;
    }
    if (g->done)
        return g;
    g->done = 1;
    if (cp == '\r' || cp == '\n' || cp == 0)
        return g;
    const stbtt_fontinfo* info = &z->face->info;
    int gi = stbtt_FindGlyphIndex(info, cp);
    int aw, lsb;
    stbtt_GetGlyphHMetrics(info, gi, &aw, &lsb);
    g->adv = (int)floorf(aw * z->scale + 0.5f) + z->bold;
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(info, gi, z->scale, z->scale, &x0, &y0, &x1, &y1);
    g->w = x1 - x0, g->h = y1 - y0, g->xoff = x0, g->yoff = y0;
    if (g->w > 0 && g->h > 0)
    {
        g->bm = (unsigned char*)malloc((size_t)(g->w * g->h));
        stbtt_MakeGlyphBitmap(info, g->bm, g->w, g->h, g->w, z->scale, z->scale, gi);
        if (!z->aa)
            for (int i = 0; i < g->w * g->h; ++i)
                g->bm[i] = g->bm[i] >= 112 ? 255 : 0;
    }
    return g;
}

static GFont* font_new(int32_t height, int weight, int italic, int underline, int strike, int quality, const char* face)
{
    GFont* f = (GFont*)calloc(1, sizeof *f);
    f->weight = weight ? weight : 400;
    f->italic = italic, f->underline = underline, f->strike = strike;
    int synth_bold;
    GFace* gf = font_face(face, f->weight >= 600, &synth_bold);
    f->sz = size_for(gf, height, synth_bold, quality != 3);
    return f;
}

GFont* gdi_font_create(uint32_t lf)
{
    char face[33];
    memcpy(face, GUEST_PTR(lf + 28), 32);
    face[32] = 0;
    return font_new((int32_t)rd32(lf), (int)rd32(lf + 16), rd8(lf + 20), rd8(lf + 21), rd8(lf + 22), rd8(lf + 26), face);
}

void gdi_font_destroy(GFont* f)
{
    if (f && f != &g_default)
        free(f);
}

GFont* gdi_default_font(void) { return &g_default; }

void gdi_font_metrics(GFont* f, int* ascent, int* descent, int* avg_width, int* max_width, int* weight, int* italic)
{
    *ascent = f->sz->ascent, *descent = f->sz->descent, *avg_width = f->sz->avg, *max_width = f->sz->maxw;
    *weight = f->weight, *italic = f->italic;
}

static int width_w(GFont* f, const uint16_t* s, int n)
{
    int w = 0;
    for (int i = 0; i < n; ++i)
        w += glyph(f->sz, s[i])->adv;
    return w;
}

int gdi_text_width(GFont* f, const char* s, int n)
{
    int w = 0;
    for (int i = 0; i < n; ++i)
        w += glyph(f->sz, from_1252((unsigned char)s[i]))->adv;
    return w;
}

static GRect isect(GRect a, GRect b)
{
    GRect r = { a.l > b.l ? a.l : b.l, a.t > b.t ? a.t : b.t, a.r < b.r ? a.r : b.r, a.b < b.b ? a.b : b.b };
    return r;
}

#define MAX_CLIP 256

static int clips(GObj* dc, const GRect* box, GRect* c)
{
    int n = gdi_dc_clip(dc, c, MAX_CLIP), k = 0;
    for (int i = 0; i < n; ++i)
    {
        GRect r = box ? isect(c[i], *box) : c[i];
        if (r.l < r.r && r.t < r.b)
            c[k++] = r;
    }
    return k;
}

static inline void blend(GBitmap* b, const GRect* c, int nc, int32_t x, int32_t y, uint32_t rgb, unsigned a)
{
    if (!a)
        return;
    for (int i = 0; i < nc; ++i)
        if (x >= c[i].l && x < c[i].r && y >= c[i].t && y < c[i].b)
        {
            if (a >= 255)
                gdi_put_rgb(b, x, y, rgb);
            else
            {
                uint32_t d = gdi_get_rgb(b, x, y), o = 0;
                for (int s = 0; s < 24; s += 8)
                    o |= ((((rgb >> s) & 0xFF) * a + ((d >> s) & 0xFF) * (255 - a) + 127) / 255) << s;
                gdi_put_rgb(b, x, y, o);
            }
            return;
        }
}

static void fill(GObj* dc, GRect r, const GRect* box, uint32_t rgb)
{
    GBitmap* b = gdi_dc_bitmap(dc);
    GRect c[MAX_CLIP];
    int nc = b ? clips(dc, box, c) : 0;
    for (int i = 0; i < nc; ++i)
    {
        GRect x = isect(r, c[i]);
        for (int32_t y = x.t; y < x.b; ++y)
            for (int32_t xx = x.l; xx < x.r; ++xx)
                gdi_put_rgb(b, xx, y, rgb);
    }
}

/* n characters, the top-left of the first cell at device (x, y), clipped also to box when given */
static void draw_run(GObj* dc, GFont* f, int32_t x, int32_t y, const uint16_t* s, int n, uint32_t rgb, const GRect* box)
{
    GBitmap* b = gdi_dc_bitmap(dc);
    if (!b)
        return;
    GRect c[MAX_CLIP];
    int nc = clips(dc, box, c);
    if (!nc)
        return;
    GSize* z = f->sz;
    int32_t base = y + z->ascent, pen = x;
    for (int i = 0; i < n; ++i)
    {
        GGlyph* g = glyph(z, s[i]);
        if (g->bm)
            for (int pass = 0; pass <= z->bold; ++pass)
                for (int gy = 0; gy < g->h; ++gy)
                {
                    int32_t py = base + g->yoff + gy;
                    int32_t px0 = pen + g->xoff + pass + (f->italic ? (base - py) / 4 : 0);
                    const unsigned char* row = g->bm + gy * g->w;
                    for (int gx = 0; gx < g->w; ++gx)
                        blend(b, c, nc, px0 + gx, py, rgb, row[gx]);
                }
        pen += g->adv;
    }
    int thick = (z->ascent + z->descent) / 14 + 1;
    if (f->underline)
        for (int t = 0; t < thick; ++t)
            for (int32_t px = x; px < pen; ++px)
                blend(b, c, nc, px, base + 1 + t, rgb, 255);
    if (f->strike)
        for (int t = 0; t < thick; ++t)
            for (int32_t px = x; px < pen; ++px)
                blend(b, c, nc, px, base - z->ascent / 3 + t, rgb, 255);
}

void gdi_text_draw(GObj* dc, GFont* f, int32_t x, int32_t y, const char* s, int n, uint32_t rgb)
{
    uint16_t* w = widen(s, n);
    draw_run(dc, f, x, y, w, n, rgb, NULL);
    free(w);
}

static GFont* dc_font(GObj* d)
{
    GObj* o = gdi_obj(d->u.dc.s.font, G_FONT);
    return o && o->u.font ? o->u.font : &g_default;
}

/* --- the shims ---------------------------------------------------------------------------------- */
static uint32_t new_font_obj(GFont* f)
{
    uint32_t h = gdi_new_obj(G_FONT);
    if (h)
        gdi_obj(h, G_FONT)->u.font = f;
    else
        gdi_font_destroy(f);
    return h;
}

static void sh_CreateFontIndirectA(Guest* g) { RET(ARG(0) ? new_font_obj(gdi_font_create(ARG(0))) : 0, 1); }

/* CreateFontA(height, width, escapement, orientation, weight, italic, underline, strikeout, charset,
 * out precision, clip precision, quality, pitch and family, face) */
static void sh_CreateFontA(Guest* g)
{
    const char* face = ARG(13) ? ARGS(13) : "";
    RET(new_font_obj(font_new((int32_t)ARG(0), (int)ARG(4), ARG(5) & 0xFF, ARG(6) & 0xFF, ARG(7) & 0xFF, (int)(ARG(11) & 0xFF), face)), 14);
}

static void write_textmetric(uint32_t tm, GFont* f, int ntm)
{
    GSize* z = f->sz;
    memset(GUEST_PTR(tm), 0, ntm ? 72 : 56);
    int h = z->ascent + z->descent;
    int em = z->em ? z->em : (int)(z->scale * (float)z->face->units_per_em + 0.5f);
    wr32(tm, (uint32_t)h), wr32(tm + 4, (uint32_t)z->ascent), wr32(tm + 8, (uint32_t)z->descent);
    wr32(tm + 12, (uint32_t)(h > em ? h - em : 0)), wr32(tm + 16, (uint32_t)z->ext_lead);
    wr32(tm + 20, (uint32_t)z->avg), wr32(tm + 24, (uint32_t)z->maxw), wr32(tm + 28, (uint32_t)f->weight);
    wr32(tm + 32, (uint32_t)z->bold), wr32(tm + 36, 96), wr32(tm + 40, 96); /* overhang: the synthesized bold */
    wr8(tm + 44, 0x20), wr8(tm + 45, 0xFF), wr8(tm + 46, 0x1F), wr8(tm + 47, 0x20);
    wr8(tm + 48, (uint8_t)f->italic), wr8(tm + 49, (uint8_t)f->underline), wr8(tm + 50, (uint8_t)f->strike);
    /* TMPF_VECTOR | TMPF_TRUETYPE, and TMPF_FIXED_PITCH, which (as GDI has it) means proportional;
     * FF_MODERN for fixed pitch, else FF_SWISS */
    wr8(tm + 51, z->face->fixed ? 0x06 | 0x30 : 0x07 | 0x20);
    wr8(tm + 52, 0);           /* ANSI_CHARSET */
    if (ntm) /* NEWTEXTMETRICA: flags, em size, cell height, average width */
        wr32(tm + 56, f->weight >= 600 ? 0x20u : 0x40u), wr32(tm + 60, 2048), wr32(tm + 64, (uint32_t)h), wr32(tm + 68, (uint32_t)z->avg);
}

static void sh_GetTextMetricsA(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || !ARG(1))
        RET(0, 2);
    write_textmetric(ARG(1), dc_font(d), 0);
    RET(1, 2);
}

/* GetTextExtentPoint32A(hdc, s, n, SIZE*) */
static void sh_GetTextExtentPoint32A(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || !ARG(3))
        RET(0, 4);
    GFont* f = dc_font(d);
    wr32(ARG(3), (uint32_t)gdi_text_width(f, ARGS(1), (int)ARG(2)));
    wr32(ARG(3) + 4, (uint32_t)(f->sz->ascent + f->sz->descent));
    RET(1, 4);
}

/* EVN_TRACE_TEXT: where the A calls' text comes from (to find where the game's Mac Roman text comes
 * in as it is): each caller's first string, and every string that isn't ASCII */
static void trace_a(const char* call, Guest* g, const char* str, int n)
{
    static int on = -1;
    static uint32_t seen[256];
    static unsigned nseen;
    if (on < 0)
        on = getenv("EVN_TRACE_TEXT") != NULL;
    if (!on)
        return;
    uint32_t from = rd32(g->esp);
    int i = 0, first = 1;
    while (i < n && (unsigned char)str[i] < 0x80)
        ++i;
    for (unsigned k = 0; k < nseen; ++k)
        if (seen[k] == from)
            first = 0;
    if (first && nseen < 256)
        seen[nseen++] = from;
    static int all = -1;
    if (all < 0)
        all = !strcmp(getenv("EVN_TRACE_TEXT"), "all");
    if (first || i < n || all)
        rt_log("[text] %s from %08x%s: %.*s\n", call, from, i < n ? " (not ASCII)" : "", n > 160 ? 160 : n, str);
}

/* --- the conversation log (tier 1) ---------------------------------------------------------------------
 * Every string the game draws goes through this file. Each one - consecutively distinct, so the
 * per-frame HUD does not flood the log - is appended, with its time, to the player's folder:
 * $EVN_HOME/conversations.log, or ~/EV Nova/conversations.log when EVN_HOME names none (EVN_HOME=0:
 * none, as it names none for the player's folder). EVN_CONVLOG=0: off. What the game considers a
 * conversation - the speaker, the mission - is the game's state, not the text's; tier 1 records the
 * text and the time, and a reader matches them up. Strings of one character, or of none but space,
 * are the HUD's, not the game's, and are not logged. */
static void conv_note(const char* s, int n)
{
    static int state = -1; /* 0: off; 1: on; 2: no folder to write to */
    static char path[1200];
    static char last[1024];
    static int have_last;
    if (state < 0)
    {
        const char* off = getenv("EVN_CONVLOG");
        state = off && *off && off[0] == '0' ? 2 : 1;
        if (state == 1)
        {
            const char* home = getenv("EVN_HOME");
            if (home && !strcmp(home, "0"))
                state = 2;
            else if (home && *home)
                snprintf(path, sizeof path, "%s%cconversations.log", home, plat_path_sep);
            else
            {
                const char* user = getenv("HOME") && *getenv("HOME") ? getenv("HOME") : getenv("USERPROFILE");
                if (user)
                    snprintf(path, sizeof path, "%s%cEV Nova%cconversations.log", user, plat_path_sep,
                        plat_path_sep);
                else
                    state = 2;
            }
        }
    }
    if (state != 1 || n < 2 || n > (int)sizeof last - 1)
        return;
    char buf[1024];
    memcpy(buf, s, (size_t)n);
    buf[n] = 0;
    int printable = 0;
    for (char* p = buf; *p; ++p)
        printable += (unsigned char)*p > 32;
    if (printable < 2)
        return;
    if (have_last && !strcmp(last, buf))
        return;
    snprintf(last, sizeof last, "%s", buf);
    have_last = 1;
    FILE* f = fopen(path, "a");
    if (!f)
        return;
    time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
        lt.tm_hour, lt.tm_min, lt.tm_sec, buf);
    fclose(f);
}

/* a string's characters as UTF-8, for the log: Mac Roman when the game's own text comes that way
 * (its two DrawTextA calls), cp1252's ASCII part otherwise - the two agree below 0x80, and the rest
 * of a Mac Roman string is rare enough that a reader can live with it */
static void conv_utf8(const uint16_t* s, int n, char* out, int max)
{
    int o = 0;
    for (int i = 0; i < n && o < max - 4; ++i)
    {
        uint32_t c = s[i];
        if (c < 0x80)
            out[o++] = (char)c;
        else if (c < 0x800)
            out[o++] = (char)(0xC0 | (c >> 6)), out[o++] = (char)(0x80 | (c & 0x3F));
        else
            out[o++] = (char)(0xE0 | (c >> 12)), out[o++] = (char)(0x80 | ((c >> 6) & 0x3F)),
                out[o++] = (char)(0x80 | (c & 0x3F));
    }
    out[o] = 0;
}

static void conv_note_a(const char* s, int n, int mac)
{
    if (!mac)
    {
        conv_note(s, n);
        return;
    }
    uint16_t* w = widen_mac(s, n);
    char buf[1024];
    conv_utf8(w, n, buf, (int)sizeof buf);
    free(w);
    conv_note(buf, (int)strlen(buf));
}

/* TextOutA(hdc, x, y, s, n): placed by the DC's text alignment, the background filled when OPAQUE */
static void sh_TextOutA(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d)
        RET(0, 5);
    GDCState* s = &d->u.dc.s;
    GFont* f = dc_font(d);
    const char* str = ARGS(3);
    int n = (int)ARG(4);
    trace_a("TextOutA", g, str, n);
    conv_note(str, n);
    int32_t x = (int32_t)ARG(1), y = (int32_t)ARG(2);
    int align = s->text_align;
    if (align & 1) /* TA_UPDATECP */
        x = s->cur_x, y = s->cur_y;
    int w = gdi_text_width(f, str, n), h = f->sz->ascent + f->sz->descent;
    int32_t left = (align & 6) == 6 ? x - w / 2 : (align & 6) == 2 ? x - w : x;
    int32_t top = (align & 24) == 24 ? y - f->sz->ascent : (align & 24) == 8 ? y - h : y;
    left += s->vp_x, top += s->vp_y;
    if (s->bk_mode == 2)
        fill(d, (GRect){ left, top, left + w, top + h }, NULL, gdi_cr_to_rgb(s->bk_color));
    uint16_t* w16 = widen(str, n);
    draw_run(d, f, left, top, w16, n, gdi_cr_to_rgb(s->text_color), NULL);
    free(w16);
    if (align & 1)
        s->cur_x = (align & 6) == 6 ? x : (align & 6) == 2 ? x - w : x + w;
    RET(1, 5);
}

/* DrawText: the text laid out in rect by the DT_ flags. Lines break at newlines (unless
 * SINGLELINE) and, with WORDBREAK, between words to fit the width. CALCRECT only measures: the rect
 * grows to the text. Returns the text's height. */
#define DT_CENTER 0x1
#define DT_RIGHT 0x2
#define DT_VCENTER 0x4
#define DT_BOTTOM 0x8
#define DT_WORDBREAK 0x10
#define DT_SINGLELINE 0x20
#define DT_EXPANDTABS 0x40
#define DT_EXTERNALLEADING 0x200
#define DT_NOCLIP 0x100
#define DT_CALCRECT 0x400
#define DT_NOPREFIX 0x800

typedef struct Line
{
    int start, len, w;
} Line;

static uint32_t draw_text(GObj* d, const uint16_t* src, int n, uint32_t rect, uint32_t flags)
{
    GDCState* s = &d->u.dc.s;
    GFont* f = dc_font(d);
    /* the text as drawn: prefixes taken out, tabs expanded */
    uint16_t* t = (uint16_t*)malloc(sizeof *t * ((size_t)n * 8 + 1));
    int m = 0, col = 0;
    for (int i = 0; i < n; ++i)
    {
        uint16_t c = src[i];
        if (c == '&' && !(flags & DT_NOPREFIX))
        {
            if (i + 1 < n && src[i + 1] == '&')
                t[m++] = '&', ++i, ++col;
            continue;
        }
        if (c == '\t' && (flags & DT_EXPANDTABS))
        {
            do
                t[m++] = ' ';
            while (++col % 8);
            continue;
        }
        if (c == '\n')
            col = 0;
        else
            ++col;
        t[m++] = c;
    }
    GRect r = { (int32_t)rd32(rect), (int32_t)rd32(rect + 4), (int32_t)rd32(rect + 8), (int32_t)rd32(rect + 12) };
    int width = r.r - r.l;
    Line* lines = (Line*)malloc(sizeof(Line) * (size_t)(m + 1));
    int nl = 0;
    int p = 0;
    while (p <= m)
    {
        /* one paragraph: up to a newline (none when SINGLELINE) */
        int e = p;
        if (!(flags & DT_SINGLELINE))
            while (e < m && t[e] != '\n')
                ++e;
        else
            e = m;
        int pe = e > p && t[e - 1] == '\r' ? e - 1 : e;
        if (flags & DT_SINGLELINE) /* CR and LF are not drawn */
        {
            int k = p;
            for (int i = p; i < pe; ++i)
                if (t[i] != '\r' && t[i] != '\n')
                    t[k++] = t[i];
            pe = k;
        }
        int a = p;
        do
        {
            int b = pe;
            if ((flags & DT_WORDBREAK) && !(flags & DT_SINGLELINE) && width_w(f, t + a, pe - a) > width)
            {
                /* the most whole words that fit (at least one) */
                int last_fit = -1, i = a;
                while (i < pe)
                {
                    while (i < pe && t[i] != ' ')
                        ++i;
                    if (width_w(f, t + a, i - a) <= width || last_fit < 0)
                        last_fit = i;
                    else
                        break;
                    if (width_w(f, t + a, i - a) > width)
                        break;
                    while (i < pe && t[i] == ' ')
                        ++i;
                }
                b = last_fit > a ? last_fit : pe;
            }
            lines[nl].start = a, lines[nl].len = b - a, lines[nl].w = width_w(f, t + a, b - a);
            ++nl;
            a = b;
            while (a < pe && t[a] == ' ')
                ++a;
        } while (a < pe);
        p = e + 1;
    }
    int lh = f->sz->ascent + f->sz->descent + ((flags & DT_EXTERNALLEADING) ? f->sz->ext_lead : 0);
    int total = nl * lh;
    uint32_t ret = (uint32_t)total;
    if (flags & DT_CALCRECT)
    {
        int maxw = 0;
        for (int i = 0; i < nl; ++i)
            maxw = lines[i].w > maxw ? lines[i].w : maxw;
        wr32(rect + 8, (uint32_t)(r.l + maxw));
        wr32(rect + 12, (uint32_t)(r.t + total));
    }
    else
    {
        int32_t y = r.t;
        if (flags & DT_SINGLELINE)
        {
            if (flags & DT_VCENTER)
                y = r.t + (r.b - r.t - lh) / 2;
            else if (flags & DT_BOTTOM)
                y = r.b - lh;
            if (flags & (DT_VCENTER | DT_BOTTOM))
                ret = (uint32_t)(y - r.t + lh);
        }
        GRect box = { r.l + s->vp_x, r.t + s->vp_y, r.r + s->vp_x, r.b + s->vp_y };
        uint32_t fg = gdi_cr_to_rgb(s->text_color), bg = gdi_cr_to_rgb(s->bk_color);
        for (int i = 0; i < nl; ++i, y += lh)
        {
            int32_t x = (flags & DT_CENTER) ? r.l + (width - lines[i].w) / 2 : (flags & DT_RIGHT) ? r.r - lines[i].w : r.l;
            int32_t dx = x + s->vp_x, dy = y + s->vp_y;
            const GRect* clip = (flags & DT_NOCLIP) ? NULL : &box;
            if (s->bk_mode == 2)
                fill(d, (GRect){ dx, dy, dx + lines[i].w, dy + lh }, clip, bg);
            draw_run(d, f, dx, dy, t + lines[i].start, lines[i].len, fg, clip);
        }
    }
    free(lines);
    free(t);
    return ret;
}

static int32_t text_len(uint32_t s, int32_t n, int wide)
{
    if (n >= 0)
        return n;
    int32_t k = 0;
    while (wide ? rd16(s + 2 * (uint32_t)k) : rd8(s + (uint32_t)k))
        ++k;
    return k;
}

/* DrawTextA(hdc, s, n, rect, flags) */
static void sh_DrawTextA(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || !ARG(3))
        RET(0, 5);
    int32_t n = text_len(ARG(1), (int32_t)ARG(2), 0);
    trace_a("DrawTextA", g, ARGS(1), n);
    int mac = mac_text(rd32(g->esp));
    conv_note_a(ARGS(1), n, mac);
    uint16_t* w = mac ? widen_mac(ARGS(1), n) : widen(ARGS(1), n);
    uint32_t r = draw_text(d, w, n, ARG(3), ARG(4));
    free(w);
    RET(r, 5);
}

/* DrawTextW: the same, its characters as they are */
static void sh_DrawTextW(Guest* g)
{
    GObj* d = gdi_obj(ARG(0), G_DC);
    if (!d || !ARG(3))
        RET(0, 5);
    int32_t n = text_len(ARG(1), (int32_t)ARG(2), 1);
    uint16_t* w = (uint16_t*)malloc(sizeof *w * (size_t)(n > 0 ? n : 1));
    char* narrow = (char*)malloc((size_t)(n > 0 ? n : 1));
    for (int32_t i = 0; i < n; ++i)
        w[i] = rd16(ARG(1) + 2 * (uint32_t)i), narrow[i] = w[i] < 0x80 ? (char)w[i] : '#';
    trace_a("DrawTextW", g, narrow, n);
    {
        char buf[1024];
        conv_utf8(w, n, buf, (int)sizeof buf);
        conv_note(buf, (int)strlen(buf));
    }
    free(narrow);
    uint32_t r = draw_text(d, w, n, ARG(3), ARG(4));
    free(w);
    RET(r, 5);
}

/* EnumFontFamiliesA(hdc, family, proc, lparam): the family named if a font answers it (fonts.c), or
 * every family the game can name; proc is FONTENUMPROCA(ENUMLOGFONTA*, NEWTEXTMETRICA*, type,
 * lparam), stdcall, and enumeration stops when it returns 0 */
typedef struct EnumCtx
{
    uint32_t proc, lparam, lf, tm, ret;
} EnumCtx;

static int enum_one(const char* family, void* ctx)
{
    EnumCtx* e = (EnumCtx*)ctx;
    uint32_t lf = e->lf;
    memset(GUEST_PTR(lf), 0, 156);
    GFont* f = font_new(-12, 400, 0, 0, 0, 0, family);
    wr32(lf, (uint32_t)(f->sz->ascent + f->sz->descent)), wr32(lf + 4, (uint32_t)f->sz->avg), wr32(lf + 16, 400);
    wr8(lf + 23, 0), wr8(lf + 24, 3), wr8(lf + 25, 2), wr8(lf + 26, 1), wr8(lf + 27, f->sz->face->fixed ? 0x31 : 0x22);
    snprintf((char*)GUEST_PTR(lf + 28), 32, "%s", family);
    snprintf((char*)GUEST_PTR(lf + 60), 64, "%s", family);
    strcpy((char*)GUEST_PTR(lf + 124), "Regular");
    write_textmetric(e->tm, f, 1);
    free(f);
    uint32_t args[4] = { lf, e->tm, 4 /* TRUETYPE_FONTTYPE */, e->lparam };
    e->ret = guest_call(e->proc, 4, args);
    return e->ret != 0;
}

static void sh_EnumFontFamiliesA(Guest* g)
{
    const char* want = ARG(1) ? ARGS(1) : NULL;
    EnumCtx e = { ARG(2), ARG(3), gheap_alloc(156 + 72, 1), 0, 1 };
    e.tm = e.lf + 156;
    if (!want)
        font_families(enum_one, &e);
    else if (font_exists(want))
        enum_one(want, &e);
    gheap_free(e.lf);
    RET(e.ret, 4);
}

static const ShimDef TEXT[] = {
    { "gdi32.dll", "CreateFontA", sh_CreateFontA },
    { "gdi32.dll", "CreateFontIndirectA", sh_CreateFontIndirectA },
    { "gdi32.dll", "GetTextMetricsA", sh_GetTextMetricsA },
    { "gdi32.dll", "GetTextExtentPoint32A", sh_GetTextExtentPoint32A },
    { "gdi32.dll", "TextOutA", sh_TextOutA },
    { "gdi32.dll", "EnumFontFamiliesA", sh_EnumFontFamiliesA },
    { "user32.dll", "DrawTextA", sh_DrawTextA },
    { "user32.dll", "DrawTextW", sh_DrawTextW },
    { NULL, NULL, NULL },
};

void gdi_text_shims(void) { thunk_register(TEXT); }

void gdi_text_init(const char* game_dir_guest)
{
    fonts_init(game_dir_guest);
    int synth_bold;
    g_default.weight = 400;
    g_default.sz = size_for(font_face("System", 0, &synth_bold), -12, 0, 1);
}
