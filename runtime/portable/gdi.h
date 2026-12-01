/* The software GDI (gdi32.c, gdi_text.c): device contexts, bitmaps, brushes, pens, fonts,
 * palettes and regions, drawn in memory. Bitmaps keep their pixels in guest memory (the game reads
 * and writes DIB sections directly), in any of the formats EV Nova uses: 1, 4 and 8 bits with a
 * color table, 16 (555 or 565, by bit masks), 24, and 32.
 *
 * Handles are small values the guest only passes back; GetObjectType tells kinds apart. */
#pragma once

#include <stdint.h>

#include "runtime.h"

typedef enum GKind
{
    G_FREE,
    G_PEN = 1,     /* OBJ_PEN */
    G_BRUSH = 2,   /* OBJ_BRUSH */
    G_DC = 3,      /* OBJ_DC (a memory DC answers OBJ_MEMDC) */
    G_PALETTE = 5, /* OBJ_PAL */
    G_FONT = 6,    /* OBJ_FONT */
    G_BITMAP = 7,  /* OBJ_BITMAP */
    G_REGION = 8,  /* OBJ_REGION */
} GKind;

typedef struct GRect
{
    int32_t l, t, r, b;
} GRect;

/* A region: non-overlapping rectangles (no particular order). */
typedef struct GRgn
{
    GRect* r;
    int n, cap;
} GRgn;

typedef struct GBitmap
{
    uint32_t bits; /* guest address of the pixel storage */
    int32_t w, h, bpp, stride;
    int bottom_up;      /* row 0 is the last in memory (a DIB with a positive height) */
    int dib;            /* a DIB section (CreateDIBSection), not a device-dependent bitmap */
    int owned;          /* bits is a gheap block of ours, freed with the bitmap */
    uint32_t masks[3];  /* red, green, blue, for 16 and 32 bits */
    uint32_t pal[256];  /* the color table (0x00RRGGBB), for 1 to 8 bits */
    int npal;
    uint32_t selected_in; /* the DC it is selected into, or 0 */
} GBitmap;

typedef struct GFont GFont; /* gdi_text.c */

typedef struct GDCState
{
    uint32_t bitmap, brush, pen, font, palette;
    uint32_t text_color, bk_color; /* COLORREF: 0x00BBGGRR */
    int bk_mode;                   /* 1 TRANSPARENT, 2 OPAQUE */
    int rop2, text_align, map_mode;
    int32_t vp_x, vp_y;            /* viewport origin (device units) */
    int32_t cur_x, cur_y;          /* the current position (logical) */
    GRgn clip;                     /* in device coordinates */
    int has_clip;
} GDCState;

typedef struct GObj
{
    GKind kind;
    int stock;
    union
    {
        struct
        {
            GDCState s;
            GDCState saved[16];
            int nsaved;
            int memory;    /* CreateCompatibleDC: its own selected bitmap */
            uint32_t hwnd; /* GetDC/BeginPaint: the window's (0: the screen) */
            /* the path being built (BeginPath ... EndPath): points, and where each figure starts */
            int32_t* path;
            int npath, cappath, in_path, path_widened;
        } dc;
        GBitmap bmp;
        struct
        {
            int style;      /* BS_SOLID 0, BS_NULL 1, BS_PATTERN 3 */
            uint32_t color; /* COLORREF */
            uint32_t pattern;
        } brush;
        struct
        {
            int style; /* PS_SOLID 0, PS_NULL 5 */
            int width;
            uint32_t color;
        } pen;
        struct
        {
            uint32_t entries[256]; /* PALETTEENTRY: R, G, B, flags */
            int n;
        } pal;
        GRgn rgn;
        GFont* font;
    } u;
} GObj;

GObj* gdi_obj(uint32_t h, GKind kind); /* NULL unless h is a live object of that kind */
uint32_t gdi_new_obj(GKind kind);

/* Pixels (gdi32.c): 0x00RRGGBB in and out, whatever the bitmap's format. */
uint32_t gdi_get_rgb(const GBitmap* b, int32_t x, int32_t y);
uint32_t gdi_rgb16(uint32_t v, const uint32_t* masks);
void gdi_put_rgb(GBitmap* b, int32_t x, int32_t y, uint32_t rgb);
/* COLORREF (0x00BBGGRR) <-> 0x00RRGGBB */
static inline uint32_t gdi_cr_to_rgb(uint32_t cr) { return ((cr & 0xFF) << 16) | (cr & 0xFF00) | ((cr >> 16) & 0xFF); }
static inline uint32_t gdi_rgb_to_cr(uint32_t rgb) { return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF); }

/* The bitmap a DC draws into (NULL if none), and the rectangles drawing is clipped to, in device
 * coordinates, already within the bitmap: n of them into out (at most max). */
GBitmap* gdi_dc_bitmap(GObj* dc);
int gdi_dc_clip(GObj* dc, GRect* out, int max);

/* Text (gdi_text.c). */
void gdi_text_init(const char* game_dir_guest);
GFont* gdi_font_create(uint32_t logfont); /* from a LOGFONTA in guest memory */
void gdi_font_destroy(GFont* f);
GFont* gdi_default_font(void);
/* metrics in pixels */
void gdi_font_metrics(GFont* f, int* ascent, int* descent, int* avg_width, int* max_width, int* weight, int* italic);
int gdi_text_width(GFont* f, const char* s, int n);
/* Draws n characters with the top-left of the first cell at (x, y) in device coordinates. */
void gdi_text_draw(GObj* dc, GFont* f, int32_t x, int32_t y, const char* s, int n, uint32_t rgb);
void gdi_text_shims(void);

/* For DirectDraw (ddraw.c): a DC over surface memory, and its release. */
uint32_t gdi_dc_for_memory(uint32_t bits, int32_t w, int32_t h, int32_t stride, int bpp, const uint32_t masks[3],
    const uint32_t* pal, int npal);
void gdi_release_memory_dc(uint32_t hdc);
/* The device gamma ramp the game set (SetDeviceGammaRamp): 3 x 256 words, red, green, blue; NULL
 * while it is the identity. */
const uint16_t* gdi_gamma_ramp(void);
/* The window's backing bitmap (what GetDC(hwnd) draws into), made on first use; NULL if none. */
GBitmap* gdi_window_bitmap(uint32_t hwnd);
/* The screen's depth as the game is told (GetDeviceCaps BITSPIXEL); DirectDraw sets it with the mode. */
void gdi_set_screen_bpp(int bpp);
int gdi_screen_bpp(void);

void gdi_init(const char* game_dir_guest);
