/* The shell (shell.h): what the runtime adds to EV Nova, drawn in software into each frame before it
 * goes to the window, in the game's own style.
 *
 * - Which screen is up: at each Flip, the return addresses on the game's stack (CE r4's code; any
 *   other build gets none of this, and its frames go to the window as they are).
 * - The side panel: when the screen is wide enough, the game is told of a screen narrower by its
 *   status bar's width. In space its picture goes on the right and the panel fills the left, so the
 *   ship is at the screen's center: the status bar's frame, mirrored, around shortcuts that press the
 *   keys the player has bound. Elsewhere the picture is centered.
 * - Settings and Controls: two buttons, at the bottom of the status bar in space and at the main
 *   menu's bottom right. Their panels pause the game: its clock stops, and the panel runs its own
 *   loop inside the Flip, pumping the window's events, until it closes.
 *
 * The look comes from the game's data: cölr 128 (the menu's and the buttons' colors and fonts) and
 * ïntf 128 (the status bar's), the last found in Nova Files and then Nova Plug-ins, as the game
 * loads them, so a TC's or a plug-in's own win. The player's settings are in settings.json, beside
 * the game's folder (EVN_SETTINGS: another file). EVN_SIDE_PANEL=0 or 1 overrides the setting. */
#include <SDL3/SDL.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#ifndef _WIN32
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "evn.h"
#include "fonts.h"
#include "gthread.h"
#include "input.h"
#include "k32.h"
#include "plat.h"
#include "shell.h"
#include "user32.h"
#include "vfile.h"
#include "vfs.h"

/* rt_image_timestamp of EV Nova.exe, Community Edition. The addresses in this file are the original
 * game's code and data, which CE's releases patch but don't move: the same in both. */
#define CE_R4 0x67101812u
#define CE_R5 0x6B1B5721u

enum
{
    SCR_NONE,
    SCR_MENU,  /* the main menu and its dialogs */
    SCR_PLAY,  /* the game: space, and what opens from it */
    SCR_OTHER, /* the splash, the intro, loading */
};

enum
{
    M_NONE,
    M_SETTINGS,
    M_CONTROLS,
    M_PLUGINS,
};

/* the widgets' ids */
enum
{
    W_NONE,
    W_SETTINGS,
    W_CONTROLS,
    W_CLOSE,
    W_OPT_FULL,
    W_OPT_SIDE,
    W_OPT_SOUND,
    W_MODAL, /* the panel itself: takes the clicks between its widgets */
    W_PLUG_LOAD,
    W_PLUG_UNLOAD,
    W_PL_APPLY,
    W_PL_FOLDER,
    W_PL_PREV,
    W_PL_NEXT,
    W_SHORT,           /* + the shortcut's index */
    W_PL_ROW = W_SHORT + 32, /* + the plug-in's index */
};

/* --- the game's keys (CE r4): its Set Keys table, a DIK code (PC set-1 scan code) each ---------- */
typedef struct KeySlot
{
    uint32_t at;
    const char* name;
} KeySlot;

static const KeySlot SHORTCUTS[] = {
    { 0x5914F8, "Map" },          { 0x591536, "Missions" }, { 0x591518, "Player Info" }, { 0x5914EE, "Hail" },
    { 0x5914F0, "Land" },         { 0x591502, "Jump" },     { 0x591506, "Board" },
};
#define N_SHORTCUTS (int)(sizeof SHORTCUTS / sizeof SHORTCUTS[0])

static const KeySlot CONTROLS[] = {
    { 0x5914EA, "Fire primary" },     { 0x5914EC, "Fire secondary" },  { 0x5914E6, "Next secondary" },
    { 0x5914E8, "Weapon safety" },    { 0x5914FA, "Cycle targets" },   { 0x5914F4, "Approach target" },
    { 0x5914EE, "Hail" },             { 0x5914F0, "Land" },            { 0x591506, "Board" },
    { 0x591504, "Jettison cargo" },   { 0x5914F8, "Map" },             { 0x5914FE, "Hyperspace mode" },
    { 0x591500, "Next destination" }, { 0x591502, "Jump" },            { 0x591518, "Player info" },
    { 0x591536, "Mission info" },     { 0x591546, "Escorts: attack" }, { 0x591548, "Escorts: defend" },
    { 0x59154A, "Escorts: hold" },    { 0x59154C, "Escorts: recall" },
};
#define N_CONTROLS (int)(sizeof CONTROLS / sizeof CONTROLS[0])

/* --- state ------------------------------------------------------------------------------------- */
typedef struct Wid
{
    int id, x, y, w, h;
} Wid;

static struct
{
    int on;      /* CE r4: the shell is up */
    float ui;    /* ddraw.ini's ui_scale */
    int sb;      /* the status bar's width: round(194 * ui) */
    int side;    /* the side panel's width (reserved off the game's screen), 0: none */
    int screen;
    char settings[1024];
    int set_side, set_mute; /* the player's settings */
    int side_at_start;
    float zoom;      /* the screen's pixels to one of the game's (user32_set_zoom) */

    /* the look */
    uint32_t btn_up, btn_down, btn_grey, menu1, menu2, list_text, list_bg, list_hi, bright, dim;
    char menu_font[64], btn_font[64], intf_font[64];
    int menu_font_sz, btn_font_sz, intf_font_sz, intf_sub_sz;
    int16_t menu_btn[12];

    /* the last frame of the game's, and the canvas made of it */
    uint32_t* last;
    int lw, lh;
    size_t lcap;
    uint32_t* cv;
    int cw, ch;
    size_t ccap;
    int16_t status_pict;  /* ïntf 128's status bar background */
    uint32_t* strip;      /* that PICT at ui_scale (sb x strip_h), for the side panel */
    int strip_h, have_strip;
    /* art with nothing to repeat below its boxes (EV Classic's, 547 tall): on a taller screen its last
     * box is stretched to the bottom, both sides. A row just inside its bottom edge, and the edge's
     * rows; stretch_in < 0: not this kind of art */
    int stretch_in, stretch_edge, stretch_end;

    Wid wid[64];
    int nwid;
    int hover, press, modal, in_modal;
    unsigned took, game_down; /* the mouse buttons whose down we took, and those the game got */
    int (*prev_key)(int scancode, int mods, int down);
} sh;

static int R(float v) { return (int)lroundf(v * sh.ui); }

/* --- settings.json ------------------------------------------------------------------------------- */
/* a file as text (a zip's member too), NUL-terminated */
static char* read_file(const char* path, size_t* n)
{
    size_t len = 0;
    unsigned char* d = vf_load(path, &len);
    char* s = d ? (char*)realloc(d, len + 1) : NULL;
    if (!s)
    {
        free(d);
        return NULL;
    }
    s[len] = 0;
    if (n)
        *n = len;
    return s;
}

/* where "key"'s value starts in the text, or NULL */
static const char* json_value(const char* text, const char* key)
{
    char q[80];
    snprintf(q, sizeof q, "\"%s\"", key);
    const char* p = text ? strstr(text, q) : NULL;
    if (!p)
        return NULL;
    p += strlen(q);
    while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\r' || *p == '\n')
        ++p;
    return p;
}

/* "key": true/false in the text, or dflt */
static int json_bool(const char* text, const char* key, int dflt)
{
    const char* p = json_value(text, key);
    return !p ? dflt : !strncmp(p, "true", 4) ? 1 : !strncmp(p, "false", 5) ? 0 : dflt;
}

/* "key": a number in the text, or dflt */
static float json_num(const char* text, const char* key, float dflt)
{
    const char* p = json_value(text, key);
    char* end;
    float v = p ? strtof(p, &end) : 0.0f;
    return p && end != p ? v : dflt;
}

/* the file with "key" set: its value replaced, or the key added; the rest kept as it is (the
 * launcher keeps its own settings in the same file) */
static void json_save_bool(const char* key, int v)
{
    char* old = read_file(sh.settings, NULL);
    const char* text = old && strchr(old, '{') ? old : "{\n}\n";
    char q[80];
    snprintf(q, sizeof q, "\"%s\"", key);
    size_t n = strlen(text) + 128;
    char* out = (char*)malloc(n);
    const char* p = strstr(text, q);
    if (p)
    {
        const char* v0 = p + strlen(q);
        while (*v0 == ' ' || *v0 == '\t' || *v0 == ':')
            ++v0;
        const char* v1 = v0;
        while (isalpha((unsigned char)*v1))
            ++v1;
        snprintf(out, n, "%.*s%s%s", (int)(v0 - text), text, v ? "true" : "false", v1);
    }
    else
    {
        const char* end = strrchr(text, '}');
        const char* last = end; /* the last value before it: a comma after it */
        while (last > text && (last[-1] == ' ' || last[-1] == '\n' || last[-1] == '\r' || last[-1] == '\t'))
            --last;
        int comma = last > text && last[-1] != '{';
        snprintf(out, n, "%.*s%s\n  %s: %s\n%s", (int)(last - text), text, comma ? "," : "", q, v ? "true" : "false", end);
    }
    FILE* f = fopen(sh.settings, "wb");
    if (f)
    {
        fputs(out, f);
        fclose(f);
    }
    else
        rt_log("[shell] cannot write %s\n", sh.settings);
    free(out);
    free(old);
}

/* --- the game's look: cölr 128 and ïntf 128 from its .rez files ----------------------------------- */
static uint32_t be32(const unsigned char* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int16_t be16(const unsigned char* p) { return (int16_t)(p[0] << 8 | p[1]); }
static uint32_t le32(const unsigned char* p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }

/* A Nova .rez file ("BRGR"): little-endian entries, then a big-endian map of types and ids. The
 * resource's bytes (malloc'd) and its size, or NULL. */
static unsigned char* rez_get(const char* path, const unsigned char type[4], int16_t id, uint32_t* size)
{
    VfFile* f = vf_open(path, PLAT_READ); /* a .rez file, or one in a zip */
    if (!f)
        return NULL;
    unsigned char h[24], *ent = NULL, *map = NULL, *out = NULL;
    if (vf_read(f, h, 24) != 24 || memcmp(h, "BRGR", 4))
        goto done;
    uint32_t base = le32(h + 16), n = le32(h + 20);
    if (!n || n > 1000000)
        goto done;
    ent = (unsigned char*)malloc((size_t)n * 12);
    if (!ent || vf_read(f, ent, n * 12) != (int64_t)n * 12)
        goto done;
    uint32_t mo = le32(ent + (n - 1) * 12), msz = le32(ent + (n - 1) * 12 + 4);
    if (msz < 8 || msz > (64u << 20) || vf_seek(f, mo, 0) < 0)
        goto done;
    map = (unsigned char*)malloc(msz);
    if (!map || vf_read(f, map, msz) != msz)
        goto done;
    uint32_t tl = be32(map), ntypes = be32(map + 4);
    for (uint32_t t = 0; t < ntypes && tl + 12 * (t + 1) <= msz; ++t)
    {
        const unsigned char* te = map + tl + 12 * t;
        if (memcmp(te, type, 4))
            continue;
        uint32_t rl = be32(te + 4), cnt = be32(te + 8);
        for (uint32_t r = 0; r < cnt && rl + 266 * (r + 1) <= msz; ++r)
        {
            const unsigned char* re = map + rl + 266 * r;
            if (be16(re + 8) != id)
                continue;
            uint32_t idx = be32(re) - base;
            if (idx >= n)
                goto done;
            uint32_t off = le32(ent + idx * 12), sz = le32(ent + idx * 12 + 4);
            out = sz && sz < (1u << 20) ? (unsigned char*)malloc(sz) : NULL;
            if (out && (vf_seek(f, off, 0) < 0 || vf_read(f, out, sz) != sz))
                free(out), out = NULL;
            if (out)
                *size = sz;
            goto done;
        }
    }
done:
    free(map);
    free(ent);
    vf_close(f);
    return out;
}

/* A PICT (version 2) with a DirectBitsRect: the status bar's art, 16 or 32 bits a pixel, PackBits
 * rows. 0x00RRGGBB pixels (malloc'd), or NULL for anything else (QuickTime-compressed, indexed). */
static uint32_t* pict_decode(const unsigned char* d, uint32_t n, int* pw, int* ph)
{
#define NEED(k) \
    if (p + (k) > n) \
        return NULL
    uint32_t p = 10;
    NEED(4);
    if ((uint16_t)be16(d + p) != 0x0011 || (uint16_t)be16(d + p + 2) != 0x02FF)
        return NULL;
    p += 4;
    for (;;)
    {
        p = (p + 1) & ~1u;
        NEED(2);
        unsigned op = (uint16_t)be16(d + p);
        p += 2;
        if (op == 0x0000 || op == 0x001E)
            continue;
        if (op == 0x0C00)
        {
            p += 24;
            continue;
        }
        if (op == 0x0001) /* the clip region: its size counts itself */
        {
            NEED(2);
            p += (uint16_t)be16(d + p);
            continue;
        }
        if (op == 0x00A0)
        {
            p += 2;
            continue;
        }
        if (op == 0x00A1)
        {
            NEED(4);
            p += 4 + (uint16_t)be16(d + p + 2);
            continue;
        }
        if (op != 0x009A)
            return NULL;
        NEED(4 + 46 + 18);
        p += 4; /* baseAddr */
        int rb = (uint16_t)be16(d + p) & 0x3FFF;
        int t = be16(d + p + 2), l = be16(d + p + 4), b = be16(d + p + 6), r = be16(d + p + 8);
        int pack = (uint16_t)be16(d + p + 12), bits = (uint16_t)be16(d + p + 28), cmps = (uint16_t)be16(d + p + 30);
        p += 46 + 18; /* the pixmap, then srcRect, dstRect, mode */
        int w = r - l, h = b - t;
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (bits != 16 && bits != 32) || rb < w * (bits == 16 ? 2 : cmps))
            return NULL;
        uint32_t* out = (uint32_t*)malloc((size_t)w * (size_t)h * 4);
        unsigned char* row = (unsigned char*)malloc((size_t)rb);
        int unit = bits == 16 ? 2 : 1;
        for (int y = 0; y < h; ++y)
        {
            memset(row, 0, (size_t)rb);
            if (rb < 8 || pack == 1)
            {
                if (p + (uint32_t)rb > n)
                    goto bad;
                memcpy(row, d + p, (size_t)rb);
                p += (uint32_t)rb;
            }
            else
            {
                if (p + 2 > n)
                    goto bad;
                uint32_t cnt = rb > 250 ? (uint16_t)be16(d + p) : d[p];
                p += rb > 250 ? 2 : 1;
                if (p + cnt > n)
                    goto bad;
                uint32_t q = p, end = p + cnt;
                int o = 0;
                while (q < end && o < rb)
                {
                    int f = d[q++];
                    if (f < 128)
                    {
                        int k = (f + 1) * unit;
                        if (q + (uint32_t)k > end || o + k > rb)
                            break;
                        memcpy(row + o, d + q, (size_t)k);
                        q += (uint32_t)k, o += k;
                    }
                    else if (f > 128)
                    {
                        if (q + (uint32_t)unit > end)
                            break;
                        for (int k = 0; k < 257 - f && o + unit <= rb; ++k, o += unit)
                            memcpy(row + o, d + q, (size_t)unit);
                        q += (uint32_t)unit;
                    }
                }
                p = end;
            }
            uint32_t* o32 = out + (size_t)y * (size_t)w;
            for (int x = 0; x < w; ++x)
                if (bits == 16)
                {
                    unsigned v = (unsigned)row[2 * x] << 8 | row[2 * x + 1];
                    o32[x] = ((v >> 10 & 31) * 255 / 31) << 16 | ((v >> 5 & 31) * 255 / 31) << 8 | (v & 31) * 255 / 31;
                }
                else /* planes: (alpha,) red, green, blue */
                    o32[x] = (uint32_t)row[(cmps - 3) * w + x] << 16 | (uint32_t)row[(cmps - 2) * w + x] << 8 | row[(cmps - 1) * w + x];
        }
        free(row);
        *pw = w, *ph = h;
        return out;
    bad:
        free(row);
        free(out);
        return NULL;
    }
#undef NEED
}

static int name_cmp(const void* a, const void* b) { return strcasecmp(*(char* const*)a, *(char* const*)b); }

/* fn(host path) for each .rez file in a guest folder and the folders in it (zips too), in the order
 * the game loads them (vfs_list: NTFS's, with an edition's plug-ins mounted in it) */
static void each_rez(const char* guest_dir, void (*fn)(const char* path), int depth)
{
    VfsEnt* e;
    int n = vfs_list(guest_dir, &e);
    for (int i = 0; i < n; ++i)
    {
        PlatStat st;
        size_t len = strlen(e[i].name);
        if (e[i].name[0] == '.' || !vf_stat(e[i].host, &st))
            continue;
        if (st.is_dir)
        {
            char g[1024];
            snprintf(g, sizeof g, "%s\\%s", guest_dir, e[i].name);
            if (depth < 4)
                each_rez(g, fn, depth + 1);
        }
        else if (len > 4 && !strcasecmp(e[i].name + len - 4, ".rez"))
            fn(e[i].host);
    }
    if (n > 0)
        vfs_list_free(e, n);
}

static const unsigned char T_COLR[4] = { 'c', 0x9A, 'l', 'r' }; /* cölr, in Mac Roman */
static const unsigned char T_INTF[4] = { 0x95, 'n', 't', 'f' }; /* ïntf */

static void cstr(char* out, const unsigned char* p, int n)
{
    int i = 0;
    for (; i < n - 1 && p[i]; ++i)
        out[i] = (char)p[i];
    out[i] = 0;
}

static void look_from(const char* path)
{
    uint32_t n;
    unsigned char* c = rez_get(path, T_COLR, 128, &n);
    if (c && n >= 224)
    {
        sh.btn_up = be32(c), sh.btn_down = be32(c + 4), sh.btn_grey = be32(c + 8);
        cstr(sh.menu_font, c + 12, 64);
        sh.menu_font_sz = be16(c + 76);
        sh.menu1 = be32(c + 78), sh.menu2 = be32(c + 82);
        for (int i = 0; i < 12; ++i)
            sh.menu_btn[i] = be16(c + 114 + 2 * i);
        sh.list_text = be32(c + 142), sh.list_bg = be32(c + 146), sh.list_hi = be32(c + 150);
        cstr(sh.btn_font, c + 158, 64);
        sh.btn_font_sz = be16(c + 222);
        rt_log("[shell] cölr 128 from %s\n", path);
    }
    free(c);
    unsigned char* t = rez_get(path, T_INTF, 128, &n);
    if (t && n >= 0xA6)
    {
        sh.bright = be32(t), sh.dim = be32(t + 4);
        cstr(sh.intf_font, t + 0x60, 64);
        sh.intf_font_sz = be16(t + 0xA0), sh.intf_sub_sz = be16(t + 0xA2);
        sh.status_pict = be16(t + 0xA4);
        rt_log("[shell] ïntf 128 from %s\n", path);
    }
    free(t);
}

static const unsigned char T_PICT[4] = { 'P', 'I', 'C', 'T' };
static unsigned char* g_pict;
static uint32_t g_pict_n;

static void pict_from(const char* path)
{
    uint32_t n;
    unsigned char* d = rez_get(path, T_PICT, sh.status_pict, &n);
    if (d)
    {
        free(g_pict);
        g_pict = d, g_pict_n = n;
    }
}

/* the status bar's art, mirrored, for the side panel: PICT ïntf names, at ui_scale */
static char g_files_guest[300], g_plugins_guest[300];
/* the game's data files, then the plug-ins chosen (a TC's: g_files_guest and g_plugins_guest) */
static void each_game_rez(const char* game_guest, void (*fn)(const char* path))
{
    static const char* const FOLDERS[] = { "Nova Files", "Nova Plug-ins" };
    for (int i = 0; i < 2; ++i)
    {
        char g[300];
        const char* at = i ? g_plugins_guest : g_files_guest;
        snprintf(g, sizeof g, "%s\\%s", at[0] ? at : game_guest, FOLDERS[i]);
        each_rez(g, fn, 0);
    }
}

static int dark(uint32_t p) { return ((p >> 16) & 255) + ((p >> 8) & 255) + (p & 255) < 60; }

/* the art's last box, found down its middle column from the bottom: the edge (lit), then black inside */
static void find_stretch(void)
{
    sh.stretch_in = -1;
    if (!sh.have_strip || sh.strip_h - R(552) >= R(48)) /* Nova's: a pattern below the boxes */
        return;
    const uint32_t* col = sh.strip + sh.sb / 2;
    int y = sh.strip_h - 1, lo = sh.strip_h - R(80) > 0 ? sh.strip_h - R(80) : 0;
    while (y > lo && dark(col[(size_t)y * (size_t)sh.sb])) /* black below the box, if any */
        --y;
    int end = y + 1;
    while (y > lo && !dark(col[(size_t)y * (size_t)sh.sb]))
        --y;
    if (y <= lo || end - (y + 1) > R(16))
        return;
    sh.stretch_in = y, sh.stretch_edge = y + 1, sh.stretch_end = end;
}

static void load_status_art(const char* game_guest)
{
    sh.stretch_in = -1; /* (sh starts zeroed: row 0 would be a box) */
    each_game_rez(game_guest, pict_from);
    int w = 0, h = 0;
    uint32_t* px = g_pict ? pict_decode(g_pict, g_pict_n, &w, &h) : NULL;
    free(g_pict);
    g_pict = NULL;
    if (!px)
    {
        rt_log("[shell] PICT %d (the status bar): %s\n", sh.status_pict, w ? "not a kind we read" : "not found");
        return;
    }
    int sw = sh.sb, shh = R((float)h);
    sh.strip = (uint32_t*)malloc((size_t)sw * (size_t)shh * 4);
    for (int y = 0; y < shh; ++y)
        for (int x = 0; x < sw; ++x)
        {
            int sx = (int)((float)x * (float)w / (float)sw), sy = (int)((float)y / sh.ui);
            sh.strip[(size_t)y * (size_t)sw + (size_t)x] = px[(size_t)(sy < h ? sy : h - 1) * (size_t)w + (size_t)(sx < w ? sx : w - 1)];
        }
    free(px);
    sh.strip_h = shh, sh.have_strip = 1;
    find_stretch();
    rt_log("[shell] PICT %d (the status bar): %d x %d%s\n", sh.status_pict, w, h,
        sh.stretch_in >= 0 ? ", its last box stretched on taller screens" : "");
}

static void load_look(const char* game_guest)
{
    /* Nova's own, should no file have them */
    sh.btn_up = 0xFFFFFF, sh.btn_down = 0x808080, sh.btn_grey = 0x262626;
    sh.menu1 = 0xFF0000, sh.menu2 = 0x800000;
    sh.list_text = 0xFFFFFF, sh.list_bg = 0x000000, sh.list_hi = 0x800000;
    sh.bright = 0xFFFFFF, sh.dim = 0x888888;
    strcpy(sh.menu_font, "Geneva"), strcpy(sh.btn_font, "Charcoal"), strcpy(sh.intf_font, "Geneva");
    sh.menu_font_sz = 9, sh.btn_font_sz = 12, sh.intf_font_sz = 12, sh.intf_sub_sz = 10;
    sh.status_pict = 700;
    static const int16_t BTN[12] = { 349, 400, 344, 464, 345, 528, 555, 401, 581, 464, 580, 528 };
    memcpy(sh.menu_btn, BTN, sizeof BTN);
    each_game_rez(game_guest, look_from);
}

/* --- text: stb_truetype in the face fonts.c finds for the game's font names -------------------- */
typedef struct TGlyph
{
    int done, w, h, xoff, yoff, adv;
    unsigned char* bm;
} TGlyph;

typedef struct TFont
{
    GFace* face;
    int px, synth;
    float scale;
    int ascent, descent;
    TGlyph g[128];
    struct TFont* next;
} TFont;

static TFont* g_tfonts;

static TFont* tfont(const char* names, int px, int bold)
{
    int synth = 0;
    GFace* f = font_face(names, bold, &synth);
    for (TFont* t = g_tfonts; t; t = t->next)
        if (t->face == f && t->px == px && t->synth == synth)
            return t;
    TFont* t = (TFont*)calloc(1, sizeof *t);
    t->face = f, t->px = px, t->synth = synth;
    t->scale = stbtt_ScaleForMappingEmToPixels(&f->info, (float)px);
    int a, d, gap;
    stbtt_GetFontVMetrics(&f->info, &a, &d, &gap);
    t->ascent = (int)ceilf((float)a * t->scale), t->descent = (int)ceilf((float)-d * t->scale);
    t->next = g_tfonts;
    g_tfonts = t;
    return t;
}

static TGlyph* tglyph(TFont* t, int c)
{
    if (c < 32 || c > 126)
        c = '?';
    TGlyph* g = &t->g[c];
    if (g->done)
        return g;
    g->done = 1;
    const stbtt_fontinfo* info = &t->face->info;
    int gi = stbtt_FindGlyphIndex(info, c), aw, lsb, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(info, gi, &aw, &lsb);
    g->adv = (int)floorf((float)aw * t->scale + 0.5f) + t->synth;
    stbtt_GetGlyphBitmapBox(info, gi, t->scale, t->scale, &x0, &y0, &x1, &y1);
    g->w = x1 - x0, g->h = y1 - y0, g->xoff = x0, g->yoff = y0;
    if (g->w > 0 && g->h > 0)
    {
        g->bm = (unsigned char*)malloc((size_t)(g->w * g->h));
        stbtt_MakeGlyphBitmap(info, g->bm, g->w, g->h, g->w, t->scale, t->scale, gi);
    }
    return g;
}

static int text_w(TFont* t, const char* s)
{
    int w = 0;
    for (; *s; ++s)
        w += tglyph(t, (unsigned char)*s)->adv;
    return w;
}

/* --- drawing into the canvas ---------------------------------------------------------------------- */
static void blend(uint32_t* p, uint32_t c, int a)
{
    if (a <= 0)
        return;
    if (a >= 255)
    {
        *p = c & 0xFFFFFF;
        return;
    }
    uint32_t d = *p;
    int r = (int)(d >> 16 & 255), g = (int)(d >> 8 & 255), b = (int)(d & 255);
    r += ((int)(c >> 16 & 255) - r) * a / 255;
    g += ((int)(c >> 8 & 255) - g) * a / 255;
    b += ((int)(c & 255) - b) * a / 255;
    *p = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static void fill(int x, int y, int w, int h, uint32_t c, int a)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > sh.cw ? sh.cw : x + w, y1 = y + h > sh.ch ? sh.ch : y + h;
    for (int j = y0; j < y1; ++j)
        for (int i = x0; i < x1; ++i)
            blend(&sh.cv[(size_t)j * (size_t)sh.cw + (size_t)i], c, a);
}

/* the canvas darker, behind a panel */
static void darken(int pct)
{
    for (size_t i = 0, n = (size_t)sh.cw * (size_t)sh.ch; i < n; ++i)
    {
        uint32_t v = sh.cv[i];
        sh.cv[i] = ((v >> 16 & 255) * (uint32_t)pct / 100) << 16 | ((v >> 8 & 255) * (uint32_t)pct / 100) << 8 | (v & 255) * (uint32_t)pct / 100;
    }
}

static uint32_t gray(int v) { v = v < 0 ? 0 : v > 255 ? 255 : v; return (uint32_t)v * 0x010101u; }

static uint32_t shade(uint32_t c, int pct)
{
    int r = (int)(c >> 16 & 255) * pct / 100, g = (int)(c >> 8 & 255) * pct / 100, b = (int)(c & 255) * pct / 100;
    r = r > 255 ? 255 : r, g = g > 255 ? 255 : g, b = b > 255 ? 255 : b;
    return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

/* brushed dark metal, like the status bar's frame: grey with a fixed grain */
static void metal(int x, int y, int w, int h, int base)
{
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i)
        {
            if (i < 0 || j < 0 || i >= sh.cw || j >= sh.ch)
                continue;
            uint32_t k = (uint32_t)i * 73856093u ^ (uint32_t)j * 19349663u;
            k ^= k >> 13, k *= 0x5BD1E995u, k ^= k >> 15;
            sh.cv[(size_t)j * (size_t)sh.cw + (size_t)i] = gray(base + (int)(k >> 28) - 8);
        }
}

/* a frame in the status bar's manner: black outside, a metal ring lit from the top left, black in */
static void frame(int x, int y, int w, int h, int ring)
{
    fill(x, y, w, h, 0, 255);
    metal(x + 1, y + 1, w - 2, h - 2, 120);
    for (int k = 0; k < ring; ++k)
    {
        fill(x + 1 + k, y + 1 + k, w - 2 - 2 * k, 1, 0xFFFFFF, 60);
        fill(x + 1 + k, y + 1 + k, 1, h - 2 - 2 * k, 0xFFFFFF, 60);
        fill(x + 1 + k, y + h - 2 - k, w - 2 - 2 * k, 1, 0, 90);
        fill(x + w - 2 - k, y + 1 + k, 1, h - 2 - 2 * k, 0, 90);
    }
    fill(x + 1 + ring, y + 1 + ring, w - 2 - 2 * ring, h - 2 - 2 * ring, 0, 255);
}

static void text_at(TFont* t, int x, int y, const char* s, uint32_t c)
{
    int base = y + t->ascent;
    for (; *s; ++s)
    {
        TGlyph* g = tglyph(t, (unsigned char)*s);
        for (int pass = 0; pass <= t->synth; ++pass)
            for (int j = 0; j < g->h; ++j)
            {
                int py = base + g->yoff + j;
                if (py < 0 || py >= sh.ch)
                    continue;
                for (int i = 0; i < g->w; ++i)
                {
                    int px = x + pass + g->xoff + i;
                    if (px >= 0 && px < sh.cw)
                        blend(&sh.cv[(size_t)py * (size_t)sh.cw + (size_t)px], c, g->bm[j * g->w + i]);
                }
            }
        x += g->adv;
    }
}

static void text_center(TFont* t, int x, int y, int w, int h, const char* s, uint32_t c)
{
    text_at(t, x + (w - text_w(t, s)) / 2, y + (h - t->ascent - t->descent) / 2, s, c);
}

static void wid_add(int id, int x, int y, int w, int h)
{
    if (sh.nwid < (int)(sizeof sh.wid / sizeof sh.wid[0]))
        sh.wid[sh.nwid++] = (Wid){ id, x, y, w, h };
}

static int wid_at(int x, int y)
{
    for (int i = sh.nwid - 1; i >= 0; --i)
    {
        const Wid* w = &sh.wid[i];
        if (x >= w->x && y >= w->y && x < w->x + w->w && y < w->y + w->h)
            return w->id;
    }
    return W_NONE;
}

/* a button: the status bar's black boxes in the game, the menu's dark reds on the main menu */
static void button(int id, int x, int y, int w, int h, const char* label, int red)
{
    int hot = sh.hover == id, down = hot && sh.press == id;
    frame(x, y, w, h, 2);
    int ix = x + 3, iy = y + 3, iw = w - 6, ih = h - 6;
    if (red)
        for (int j = 0; j < ih; ++j)
            fill(ix, iy + j, iw, 1, shade(hot ? sh.menu1 : sh.menu2, (down ? 45 : 85) - 50 * j / (ih > 1 ? ih : 1)), 255);
    else if (hot)
        fill(ix, iy, iw, ih, sh.list_hi, down ? 255 : 150);
    TFont* f = tfont(sh.btn_font, R((float)sh.btn_font_sz), 0);
    uint32_t c = down ? sh.btn_down : red || hot ? sh.btn_up : sh.dim;
    text_center(f, ix, iy, iw, ih, label, c);
    wid_add(id, x, y, w, h);
}

/* --- the side panel ------------------------------------------------------------------------------- */
/* In status-bar coordinates (ïntf 128, at ui_scale 1): its radar box (8,8)-(184,184) and the cargo
 * box's bottom (552); the gap between the nav and weapon boxes (286..300), a plain metal band. */
static int panel_w(void);
/* A screen taller than the status bar's art: the game leaves black below it. The art's bottom
 * pattern again there, as the side panel has it (only where the game drew nothing). */
static void status_below(int sbx, int h)
{
    if (sh.stretch_in >= 0 && h > sh.strip_h && sbx >= 0 && sbx + sh.sb <= sh.cw)
    {
        /* the last box down to the screen's bottom: over the art's own edge, then where the game
         * drew nothing */
        int en = sh.stretch_end - sh.stretch_edge;
        for (int y = sh.stretch_edge; y < h; ++y)
        {
            int sy = y >= h - en ? sh.stretch_edge + (y - (h - en)) : sh.stretch_in;
            uint32_t* o = &sh.cv[(size_t)y * (size_t)sh.cw + (size_t)sbx];
            const uint32_t* in = &sh.strip[(size_t)sy * (size_t)sh.sb];
            for (int x = 0; x < sh.sb; ++x)
                if (y < sh.strip_h || !(o[x] & 0xFFFFFF))
                    o[x] = in[x];
        }
        return;
    }
    int b = R(552), span = sh.strip_h - b > R(200) ? R(200) : sh.strip_h - b;
    if (!sh.have_strip || h <= sh.strip_h || span < R(48) || sbx < 0 || sbx + sh.sb > sh.cw)
        return;
    for (int y = sh.strip_h; y < h; ++y)
    {
        int sy = sh.strip_h - span + (y - sh.strip_h) % span;
        uint32_t* o = &sh.cv[(size_t)y * (size_t)sh.cw + (size_t)sbx];
        const uint32_t* in = &sh.strip[(size_t)sy * (size_t)sh.sb];
        for (int x = 0; x < sh.sb; ++x)
            if (!(o[x] & 0xFFFFFF))
                o[x] = in[x];
    }
}

static void side_panel(int h)
{
    int S = panel_w(); /* the strip's width (sh.sb) and the columns cut off the game's width */
    int t = R(8), l = R(8), r = R(184), b = R(552), sep = R(184), sep_n = R(300) - R(286), box2 = sep + sep_n;
    int side0 = R(16), side_n = R(176) - R(16);
    if (b > h)
        b = h;
    /* art whose last box stretches (find_stretch): the second screen goes down to its edge, at the
     * screen's bottom */
    int en = sh.stretch_in >= 0 && h > sh.strip_h ? sh.stretch_end - sh.stretch_edge : 0;
    if (en)
        b = h - en;
    uint32_t inside = sh.have_strip && sh.strip_h > R(100) ? sh.strip[(size_t)R(100) * (size_t)sh.sb + (size_t)R(30)] : 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < S; ++x)
        {
            int sx = S - 1 - x; /* mirrored; the columns beyond the strip: its outer edge */
            if (sx >= sh.sb)
                sx = sh.sb - 1;
            uint32_t* o = &sh.cv[(size_t)y * (size_t)sh.cw + (size_t)x];
            int in_screens = y >= t && y < b;
            if (in_screens && y >= sep && y < box2 && sh.have_strip)
            {
                int sy = R(286) + (y - sep);
                *o = sh.strip[(size_t)(sy < sh.strip_h ? sy : sh.strip_h - 1) * (size_t)sh.sb + (size_t)sx];
                continue;
            }
            if (in_screens && sx >= l && sx < r)
            {
                *o = inside; /* the art's own boxes' inside: black in Nova, dark green in EV Classic */
                continue;
            }
            if (!sh.have_strip)
            {
                *o = 0x202020;
                continue;
            }
            int sy = in_screens ? side0 + (y - t) % side_n : en && y >= b ? sh.stretch_edge + (y - b) : y;
            if (sy >= sh.strip_h) /* a screen taller than the art: its bottom's pattern again, when it */
            {                      /* has one below the boxes; else black, as the game leaves it */
                int span = sh.strip_h - b > R(200) ? R(200) : sh.strip_h - b;
                if (span < R(48))
                {
                    *o = 0;
                    continue;
                }
                sy = sh.strip_h - span + (sy - sh.strip_h) % span;
            }
            *o = sh.strip[(size_t)sy * (size_t)sh.sb + (size_t)sx];
        }
    if (!sh.have_strip)
    {
        metal(0, 0, S, h, 70);
        fill(S - r, t, r - l, b - t, 0, 255);
        fill(S - r, sep, r - l, sep_n, 0x202020, 255);
    }
    /* the first screen: the shortcuts */
    int x0 = S - r, w = r - l;
    TFont* head = tfont(sh.intf_font, R((float)sh.intf_sub_sz), 0);
    TFont* f = tfont(sh.intf_font, R((float)sh.intf_font_sz), 0);
    int hy = t + R(4);
    text_center(head, x0, hy, w, R(14), "Shortcuts", sh.dim);
    int rh = (sep - hy - R(18) - R(4)) / N_SHORTCUTS, y = hy + R(18);
    for (int i = 0; i < N_SHORTCUTS; ++i, y += rh)
    {
        int id = W_SHORT + i, hot = sh.hover == id, down = hot && sh.press == id;
        int bx = x0 + R(6), bw = w - R(12), bh = rh - R(3);
        if (hot)
            fill(bx, y, bw, bh, sh.list_hi, down ? 255 : 170);
        fill(bx, y + bh, bw, 1, sh.dim, 60);
        text_at(f, bx + R(6), y + (bh - f->ascent - f->descent) / 2, SHORTCUTS[i].name, hot ? sh.bright : sh.list_text);
        int dik = (int)(int16_t)rd16(SHORTCUTS[i].at), sc = input_scancode_of_dik(dik);
        const char* k = sc ? SDL_GetScancodeName((SDL_Scancode)sc) : "";
        if (!strncmp(k, "Left ", 5))
            k += 5;
        text_at(head, bx + bw - R(6) - text_w(head, k), y + (bh - head->ascent - head->descent) / 2, k, sh.dim);
        wid_add(id, bx, y, bw, bh);
    }
    /* the second: the ships in the system, with an IFF outfit (once the game's ship table is read) */
    text_center(f, x0, box2, w, b - box2, "IFF Offline", sh.dim);
}

/* --- the panels ----------------------------------------------------------------------------------- */
static int is_full(void) { return user32_is_fullscreen(); }

static void checkbox_row(int id, int x, int y, int w, int h, const char* label, const char* note, int on)
{
    int hot = sh.hover == id;
    if (hot)
        fill(x, y, w, h, sh.list_hi, sh.press == id ? 255 : 150);
    int bs = R(12), bx = x + R(8), by = y + (h - bs) / 2;
    fill(bx, by, bs, bs, sh.dim, 255);
    fill(bx + 1, by + 1, bs - 2, bs - 2, 0, 255);
    if (on)
        fill(bx + 3, by + 3, bs - 6, bs - 6, sh.menu1, 255);
    TFont* f = tfont(sh.intf_font, R((float)sh.intf_font_sz), 0);
    TFont* s = tfont(sh.intf_font, R((float)sh.intf_sub_sz), 0);
    text_at(f, bx + bs + R(10), y + (h - f->ascent - f->descent) / 2, label, sh.list_text);
    if (note)
        text_at(s, x + w - R(8) - text_w(s, note), y + (h - s->ascent - s->descent) / 2, note, sh.dim);
    wid_add(id, x, y, w, h);
}

static void plugins_panel(void);

static void modal_panel(void)
{
    darken(45);
    if (sh.modal == M_PLUGINS)
    {
        plugins_panel();
        return;
    }
    int pw = sh.modal == M_CONTROLS ? R(460) : R(400);
    int rows = sh.modal == M_CONTROLS ? (N_CONTROLS + 1) / 2 : 3;
    int rh = sh.modal == M_CONTROLS ? R(20) : R(28);
    int ph = R(48) + rows * rh + R(76) + (sh.modal == M_SETTINGS ? R(18) : 0);
    int px = (sh.cw - pw) / 2, py = (sh.ch - ph) / 2;
    frame(px, py, pw, ph, 4);
    wid_add(W_MODAL, px, py, pw, ph);
    TFont* title = tfont(sh.btn_font, R((float)sh.btn_font_sz + 4), 1);
    TFont* f = tfont(sh.intf_font, R((float)sh.intf_font_sz), 0);
    TFont* s = tfont(sh.intf_font, R((float)sh.intf_sub_sz), 0);
    text_center(title, px, py + R(10), pw, R(24), sh.modal == M_CONTROLS ? "CONTROLS" : "SETTINGS", sh.bright);
    fill(px + R(20), py + R(38), pw - R(40), 1, sh.menu2, 255);
    int y = py + R(48), ix = px + R(16), iw = pw - R(32);
    if (sh.modal == M_SETTINGS)
    {
        int full = is_full();
        checkbox_row(W_OPT_FULL, ix, y, iw, rh - R(2), "Full screen", "Alt+Enter, Cmd+F", full);
        y += rh;
        checkbox_row(W_OPT_SIDE, ix, y, iw, rh - R(2), "Side panel in space",
            sh.set_side != sh.side_at_start ? "from the next start"
            : sh.set_side && !sh.side ? "the screen is too narrow" : NULL, sh.set_side);
        y += rh;
        checkbox_row(W_OPT_SOUND, ix, y, iw, rh - R(2), "Sound effects", NULL, !sh.set_mute);
        y += rh;
        text_center(s, px, y + R(6), pw, R(16), "Nova's own preferences: Set Prefs, on the main menu.", sh.dim);
        text_center(s, px, y + R(24), pw, R(16), "Zoom: in the launcher, before you play.", sh.dim);
    }
    else
    {
        int cw = iw / 2;
        for (int i = 0; i < N_CONTROLS; ++i)
        {
            int cx = ix + (i / rows) * cw, cy = y + (i % rows) * rh;
            int dik = (int)(int16_t)rd16(CONTROLS[i].at), sc = input_scancode_of_dik(dik);
            const char* k = sc ? SDL_GetScancodeName((SDL_Scancode)sc) : "-";
            if (!strncmp(k, "Left ", 5))
                k += 5;
            text_at(f, cx + R(8), cy + (rh - f->ascent - f->descent) / 2, CONTROLS[i].name, sh.list_text);
            text_at(f, cx + cw - R(12) - text_w(f, k), cy + (rh - f->ascent - f->descent) / 2, k, sh.menu1);
        }
        y += rows * rh;
        text_center(s, px, y + R(6), pw, R(16), "Arrow keys fly the ship. Change the keys in Set Prefs.", sh.dim);
    }
    int bw = R(96), bh = R(26);
    button(W_CLOSE, px + (pw - bw) / 2, py + ph - bh - R(14), bw, bh, "Close", 1);
}

/* --- editions: each game's own plug-ins and pilots ------------------------------------------------
 * The player's folder (EVN_HOME; ~/EV Nova by default; 0: none, and the game's own folders serve)
 * holds a folder per edition (EVN_EDITION; "EV Nova" by default) with Plugins/ (a .rez file or a
 * folder each), Pilots/ and edition.json (the plug-ins chosen, by name). The game finds the chosen
 * ones in its Nova Plug-ins folder - a .rez file mounted there as it is, a folder's .rez files each
 * at the top (ed_mount_flat) - and its Pilots folder is the edition's. Nothing is copied, moved or
 * linked. A change restarts the game, since Nova reads its data once at the start; its Last Pilot
 * opens the same pilot again (on Windows the host's watcher starts it again: SHELL_RESTART_EXIT). */
#define MAX_PLUG 256
static struct
{
    int on;
    char name[64], dir[1024], root[1024];
    char tc[1024];  /* a TC's folder (host), or "": the edition is Nova itself */
    char tc_plugins[1100]; /* the TC's own plug-ins folder ("Plug-Ins" or "Nova Plug-ins"), or "" */
    char* avail[MAX_PLUG];
    char* src[MAX_PLUG]; /* the folder each is in: the edition's Plugins, or the TC's own */
    int navail, chosen[MAX_PLUG], pick[MAX_PLUG], page;
    int argc;
    char** argv;
} ed;

/* the plug-ins in a folder, added to the list: .rez files, folders and zips (read in place, as
 * folders: vfile.h); a name already listed (the edition's own, over the TC's) is skipped */
static void ed_scan_add(const char* d)
{
    VfDir* dir = vf_dir_open(d);
    if (!dir)
        return;
    for (const char* e; (e = vf_dir_next(dir)) && ed.navail < MAX_PLUG;)
    {
        if (e[0] == '.')
            continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", d, e);
        PlatStat st;
        size_t len = strlen(e);
        if (!vf_stat(p, &st) || !(st.is_dir || (len > 4 && !strcasecmp(e + len - 4, ".rez"))))
            continue;
        int dup = 0;
        for (int i = 0; i < ed.navail && !dup; ++i)
            dup = !strcmp(ed.avail[i], e);
        if (!dup)
            ed.avail[ed.navail] = strdup(e), ed.src[ed.navail++] = strdup(d);
    }
    vf_dir_close(dir);
}

typedef struct
{
    char *name, *src;
} PlugEnt;
static int plug_cmp(const void* a, const void* b) { return strcasecmp(((const PlugEnt*)a)->name, ((const PlugEnt*)b)->name); }

/* the plug-ins there are, in name order: the edition's Plugins, then a TC's own */
static void ed_list(void)
{
    for (int i = 0; i < ed.navail; ++i)
        free(ed.avail[i]), free(ed.src[i]);
    ed.navail = 0;
    char d[1100];
    snprintf(d, sizeof d, "%s/Plugins", ed.dir);
    ed_scan_add(d);
    if (ed.tc_plugins[0])
        ed_scan_add(ed.tc_plugins);
    PlugEnt e[MAX_PLUG];
    for (int i = 0; i < ed.navail; ++i)
        e[i].name = ed.avail[i], e[i].src = ed.src[i];
    qsort(e, (size_t)ed.navail, sizeof e[0], plug_cmp);
    for (int i = 0; i < ed.navail; ++i)
        ed.avail[i] = e[i].name, ed.src[i] = e[i].src;
}

/* the plug-ins chosen, from edition.json; 0 when there's none yet */
static int ed_read(void)
{
    memset(ed.chosen, 0, sizeof ed.chosen);
    char p[1100];
    snprintf(p, sizeof p, "%s/edition.json", ed.dir);
    char* s = read_file(p, NULL);
    int had = s != NULL;
    const char* q = s ? strstr(s, "\"plugins\"") : NULL;
    q = q ? strchr(q, '[') : NULL;
    const char* end = q ? strchr(q, ']') : NULL;
    while (q && end)
    {
        const char* a = strchr(q, '"');
        if (!a || a > end)
            break;
        char name[512];
        int n = 0;
        for (++a; *a && *a != '"' && n < 511; ++a)
        {
            if (*a == '\\' && a[1])
                ++a;
            name[n++] = *a;
        }
        name[n] = 0;
        for (int i = 0; i < ed.navail; ++i)
            if (!strcmp(ed.avail[i], name))
                ed.chosen[i] = 1;
        if (!*a)
            break;
        q = a + 1;
        end = strchr(q, ']');
    }
    free(s);
    return had;
}

static void ed_write(const int* set)
{
    char p[1100];
    snprintf(p, sizeof p, "%s/edition.json", ed.dir);
    FILE* f = fopen(p, "wb");
    if (!f)
    {
        rt_log("[shell] cannot write %s\n", p);
        return;
    }
    fputs("{\n  \"plugins\": [", f);
    int first = 1;
    for (int i = 0; i < ed.navail; ++i)
        if (set[i])
        {
            fputs(first ? "\n    \"" : ",\n    \"", f);
            first = 0;
            for (const char* c = ed.avail[i]; *c; ++c)
            {
                if (*c == '"' || *c == '\\')
                    fputc('\\', f);
                fputc(*c, f);
            }
            fputc('"', f);
        }
    fputs(first ? "]\n}\n" : "\n  ]\n}\n", f);
    fclose(f);
}

static int ed_count(const int* set)
{
    int n = 0;
    for (int i = 0; i < ed.navail; ++i)
        n += set[i] != 0;
    return n;
}

/* A plug-in that is a folder (or a zip, read as one) has its .rez files mounted at the top of the
 * game's plug-ins folder, each named "<plug-in> - <its path>": the game reads only that level (a
 * folder there it lists but never opens). Files under an "Optional" folder are left to the player,
 * as the plug-in's maker meant. */
static int ed_mount_flat(const char* g, const char* prefix, const char* dir, int depth)
{
    VfDir* d = depth < 6 ? vf_dir_open(dir) : NULL;
    if (!d)
        return 0;
    char* names[512];
    int n = 0;
    for (const char* e; (e = vf_dir_next(d)) && n < 512;)
        if (e[0] != '.' && strcasecmp(e, "__MACOSX"))
            names[n++] = strdup(e);
    vf_dir_close(d);
    int mounted = 0;
    for (int i = 0; i < n; ++i)
    {
        char p[1400];
        snprintf(p, sizeof p, "%s%c%s", dir, plat_path_sep, names[i]);
        PlatStat st;
        size_t len = strlen(names[i]);
        if (vf_stat(p, &st) && st.is_dir)
        {
            if (strcasecmp(names[i], "Optional"))
            {
                /* a zip's one folder is often the plug-in's own name: not said twice */
                char sub[300];
                if (depth == 0 && !strcasecmp(names[i], prefix))
                    snprintf(sub, sizeof sub, "%s", prefix);
                else
                    snprintf(sub, sizeof sub, "%s - %s", prefix, names[i]);
                mounted += ed_mount_flat(g, sub, p, depth + 1);
            }
        }
        else if (len > 4 && !strcasecmp(names[i] + len - 4, ".rez"))
        {
            char as[300];
            snprintf(as, sizeof as, "%s - %s", prefix, names[i]);
            vfs_mount_entry(g, as, p);
            ++mounted;
        }
        free(names[i]);
    }
    return mounted;
}

/* The game's plug-ins folder (guest g): .loaded/, an empty folder of the edition's, with each plug-in
 * chosen mounted into it from wherever it is (the edition's Plugins, the TC's own). Older builds
 * linked them there: links are the only thing ever removed from it. */
static void ed_mount(const char* g)
{
    char d[1100];
    snprintf(d, sizeof d, "%s/.loaded", ed.dir);
    plat_mkdir(d);
#ifndef _WIN32
    PlatDir* dir = plat_dir_open(d);
    char* old[MAX_PLUG];
    int n = 0;
    for (const char* e; dir && (e = plat_dir_next(dir)) && n < MAX_PLUG;)
        old[n++] = strdup(e);
    if (dir)
        plat_dir_close(dir);
    for (int i = 0; i < n; ++i)
    {
        char p[1400];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", d, old[i]);
        if (!lstat(p, &st) && S_ISLNK(st.st_mode))
            unlink(p);
        free(old[i]);
    }
#endif
    vfs_mount(g, d);
    for (int i = 0; i < ed.navail; ++i)
        if (ed.chosen[i])
        {
            char from[1400];
            snprintf(from, sizeof from, "%s%c%s", ed.src[i], plat_path_sep, ed.avail[i]);
            PlatStat st;
            if (!vf_stat(from, &st) || !st.is_dir)
            {
                vfs_mount_entry(g, ed.avail[i], from);
                continue;
            }
            /* the folder's name without .zip (or .evn, .evo, .ev) names its files */
            char prefix[200];
            snprintf(prefix, sizeof prefix, "%s", ed.avail[i]);
            char* dot = strrchr(prefix, '.');
            if (dot && dot != prefix && (!strcasecmp(dot, ".zip") || !strcasecmp(dot, ".evn") ||
                                         !strcasecmp(dot, ".evo") || !strcasecmp(dot, ".ev")))
                *dot = 0;
            int n = ed_mount_flat(g, prefix, from, 0);
            rt_log("[shell] plug-in %s: %d file%s\n", ed.avail[i], n, n == 1 ? "" : "s");
        }
}

/* --- a TC: a game folder of its own, as CE plays one from its .nplay --------------------------- */
#define TC_GUEST "C:\\TC"
/* where the shell and the fonts read the game's data: the TC's (with no Nova Files of its own, the
 * game's, as CE falls back), and where the chosen plug-ins are */

/* an entry of d named like name, any case (a TC from a Mac: "Plug-Ins"); out: its path */
static int find_ci(const char* d, const char* name, char* out, size_t n)
{
    VfDir* dir = vf_dir_open(d);
    if (!dir)
        return 0;
    int found = 0;
    for (const char* e; !found && (e = vf_dir_next(dir));)
        if (!strcasecmp(e, name))
            snprintf(out, n, "%s/%s", d, e), found = 1;
    vf_dir_close(dir);
    return found;
}

/* the .nplay file in a folder, if any */
static int find_nplay(const char* d, char* out, size_t n)
{
    VfDir* dir = vf_dir_open(d);
    if (!dir)
        return 0;
    int found = 0;
    for (const char* e; !found && (e = vf_dir_next(dir));)
    {
        size_t len = strlen(e);
        if (len > 6 && !strcasecmp(e + len - 6, ".nplay"))
            snprintf(out, n, "%s/%s", d, e), found = 1;
    }
    vf_dir_close(dir);
    return found;
}

static int is_tc(const char* d)
{
    char p[1400];
    return find_ci(d, "Nova Files", p, sizeof p) || find_nplay(d, p, sizeof p);
}

/* a .nplay's "name" (JSON), or "" */
static void nplay_name(const char* path, char* out, size_t n)
{
    out[0] = 0;
    char* s = read_file(path, NULL);
    const char* q = s ? strstr(s, "\"name\"") : NULL;
    q = q ? strchr(q + 6, '"') : NULL;
    if (q)
    {
        size_t k = 0;
        for (++q; *q && *q != '"' && k + 1 < n; ++q)
        {
            if (*q == '\\' && q[1])
                ++q;
            out[k++] = *q;
        }
        out[k] = 0;
    }
    free(s);
}

/* The TC asked for: EVN_TC, or the game's second argument, each a TC's folder or its .nplay (CE
 * takes a .nplay's folder). out: its folder; name: the edition it is, from the .nplay. */
static int tc_asked(char* out, size_t n, char* name, size_t nn)
{
    const char* t = getenv("EVN_TC");
    if (!t || !*t)
        t = ed.argc > 2 ? ed.argv[2] : NULL;
    name[0] = 0;
    if (!t || !*t)
        return 0;
    PlatStat st;
    if (!vf_stat(t, &st))
    {
        rt_log("[shell] no TC at %s\n", t);
        return 0;
    }
    char np[1400] = "";
    if (st.is_dir)
    {
        snprintf(out, n, "%s", t);
        find_nplay(out, np, sizeof np);
    }
    else
    {
        snprintf(np, sizeof np, "%s", t);
        snprintf(out, n, "%s", t);
        char* cut = strrchr(out, '/');
        if (cut)
            *cut = 0;
        else
            snprintf(out, n, ".");
    }
    if (np[0])
        nplay_name(np, name, nn);
    if (!name[0]) /* the folder's name */
    {
        const char* b = strrchr(out, '/');
        snprintf(name, nn, "%s", b ? b + 1 : out);
    }
    return 1;
}

/* the TC in a folder: a folder in it (or a zip) with Nova Files or a .nplay, or one a level down
 * (a zip of the TC's folder) */
static int tc_in(const char* d, char* out, size_t n, int depth)
{
    VfDir* dir = vf_dir_open(d);
    if (!dir)
        return 0;
    char* names[64];
    int k = 0;
    for (const char* e; (e = vf_dir_next(dir)) && k < 64;)
        if (e[0] != '.' && strcasecmp(e, "Plugins") && strcasecmp(e, "Pilots") && strcasecmp(e, ".loaded"))
            names[k++] = strdup(e);
    vf_dir_close(dir);
    qsort(names, (size_t)k, sizeof names[0], name_cmp);
    int found = 0;
    for (int i = 0; i < k; ++i)
    {
        char p[1400];
        PlatStat st;
        snprintf(p, sizeof p, "%s/%s", d, names[i]);
        if (!found && vf_stat(p, &st) && st.is_dir)
        {
            if (is_tc(p))
                snprintf(out, n, "%s", p), found = 1;
            else if (depth < 1)
                found = tc_in(p, out, n, depth + 1);
        }
        free(names[i]);
    }
    return found;
}

/* the TC in the edition's folder, as downloaded */
static int tc_in_edition(char* out, size_t n) { return tc_in(ed.dir, out, n, 0); }

/* a new edition's Pilots: the TC's own pilots copied in (its sample pilot, its Last Pilot) */
static void seed_pilots(const char* pilots)
{
    char from[1400];
    if (!find_ci(ed.tc, "Pilots", from, sizeof from))
        return;
    PlatDir* dir = plat_dir_open(pilots);
    int empty = 1;
    for (const char* e; dir && (e = plat_dir_next(dir));)
        if (e[0] != '.')
            empty = 0;
    if (dir)
        plat_dir_close(dir);
    if (!empty)
        return;
    VfDir* from_dir = vf_dir_open(from);
    for (const char* e; from_dir && (e = vf_dir_next(from_dir));)
    {
        if (e[0] == '.')
            continue;
        char a[1500], b[1500];
        size_t sz = 0;
        snprintf(a, sizeof a, "%s/%s", from, e);
        snprintf(b, sizeof b, "%s/%s", pilots, e);
        unsigned char* data = vf_load(a, &sz);
        FILE* f = data ? fopen(b, "wb") : NULL;
        if (f)
            fwrite(data, 1, sz, f), fclose(f), rt_log("[shell] the TC's pilot %s copied in\n", e);
        free(data);
    }
    vf_dir_close(from_dir);
}

static void ed_setup(const char* game_guest)
{
    char d[1100], g[300];
    snprintf(g, sizeof g, "%s\\Nova Plug-ins", game_guest);
    snprintf(g_files_guest, sizeof g_files_guest, "%s", game_guest);
    snprintf(g_plugins_guest, sizeof g_plugins_guest, "%s", game_guest);
    char tc_name[64];
    int asked = tc_asked(ed.tc, sizeof ed.tc, tc_name, sizeof tc_name);
    const char* home = getenv("EVN_HOME");
    /* the user's folder: HOME, or on Windows USERPROFILE (as the launcher's editions.rs) */
    const char* user = getenv("HOME") && *getenv("HOME") ? getenv("HOME") : getenv("USERPROFILE");
    if (home && !strcmp(home, "0"))
        home = NULL;
    else if (home && *home)
        snprintf(ed.root, sizeof ed.root, "%s", home);
    else if (user && *user)
        snprintf(ed.root, sizeof ed.root, "%s%cEV Nova", user, plat_path_sep), home = ed.root;
    if (home)
    {
        const char* name = getenv("EVN_EDITION");
        snprintf(ed.name, sizeof ed.name, "%s", name && *name ? name : asked ? tc_name : "EV Nova");
        snprintf(ed.dir, sizeof ed.dir, "%s/%s", ed.root, ed.name);
        plat_mkdir(ed.root);
        plat_mkdir(ed.dir);
        if (!asked)
            tc_in_edition(ed.tc, sizeof ed.tc);
        const char* root = game_guest;
        if (ed.tc[0])
        {
            /* as a .nplay does it: the TC's folder is the game's first argument, and CE makes it
             * the current folder, where it looks for Nova Files, Nova Plug-ins and Pilots */
            root = TC_GUEST;
            vfs_mount(TC_GUEST, ed.tc);
            k32_set_args("\"" TC_GUEST "\"");
            char p[1400];
            if (find_ci(ed.tc, "Nova Files", p, sizeof p))
                snprintf(g_files_guest, sizeof g_files_guest, "%s", TC_GUEST);
            if (find_ci(ed.tc, "Nova Plug-ins", p, sizeof p) || find_ci(ed.tc, "Plug-ins", p, sizeof p))
                snprintf(ed.tc_plugins, sizeof ed.tc_plugins, "%s", p);
            snprintf(g_plugins_guest, sizeof g_plugins_guest, "%s", TC_GUEST);
            snprintf(g, sizeof g, "%s\\Nova Plug-ins", TC_GUEST);
        }
        snprintf(d, sizeof d, "%s/Pilots", ed.dir);
        plat_mkdir(d);
        if (ed.tc[0])
            seed_pilots(d);
        snprintf(d, sizeof d, "%s/Plugins", ed.dir);
        plat_mkdir(d);
        ed_list();
        if (!ed_read() && ed.tc_plugins[0])
            for (int i = 0; i < ed.navail; ++i) /* a new TC edition: its own plug-ins, as CE loads them */
                ed.chosen[i] = !strcmp(ed.src[i], ed.tc_plugins);
        ed_mount(g);
        snprintf(g, sizeof g, "%s\\Pilots", root);
        snprintf(d, sizeof d, "%s/Pilots", ed.dir);
        vfs_mount(g, d);
        ed.on = 1;
        rt_log("[shell] edition %s (%s): %d of its %d plug-ins%s%s\n", ed.name, ed.dir, ed_count(ed.chosen), ed.navail,
            ed.tc[0] ? "; the TC in " : "", ed.tc);
        fonts_use_tc(ed.tc[0] ? TC_GUEST : NULL, g_files_guest);
        return;
    }
    /* no editions: the game's own folder, all of it loaded, as Nova does */
    if (vfs_host_path(g, d, sizeof d))
        ed_scan_add(d);
    for (int i = 0; i < ed.navail; ++i)
        ed.chosen[i] = 1;
}

static void ed_restart(void)
{
#ifndef _WIN32
    rt_log("[shell] restarting with %d plug-ins\n", ed_count(ed.pick));
    /* a scripted run: EVN_INPUT_RESTART is its script after the restart ("a;b": a, then b after
     * the next one) */
    char next[2048];
    snprintf(next, sizeof next, "%s", getenv("EVN_INPUT_RESTART") ? getenv("EVN_INPUT_RESTART") : "");
    char* rest = strchr(next, ';');
    if (rest)
        *rest++ = 0;
    if (next[0])
        setenv("EVN_INPUT", next, 1);
    else
        unsetenv("EVN_INPUT");
    if (rest && *rest)
        setenv("EVN_INPUT_RESTART", rest, 1);
    else
        unsetenv("EVN_INPUT_RESTART");
    fflush(NULL);
    execv(ed.argv[0], ed.argv);
    rt_log("[shell] cannot restart (%s): the plug-ins change at the next start\n", strerror(errno));
#else
    /* no exec: the host's watcher starts the game again (boot.c), and moves a scripted run on to
     * its next script as above */
    if (getenv("EVN_GAME_CHILD"))
    {
        rt_log("[shell] restarting with %d plug-ins\n", ed_count(ed.pick));
        fflush(NULL);
        _Exit(SHELL_RESTART_EXIT);
    }
    rt_log("[shell] cannot restart here: the plug-ins change at the next start\n");
#endif
}

#ifdef _WIN32
#define PLAT_URL_KEEP ":"
#else
#define PLAT_URL_KEEP ""
#endif

static void open_folder(const char* path)
{
    char abs_path[1024], url[3200], *o = url;
#ifndef _WIN32
    if (!realpath(path, abs_path))
        snprintf(abs_path, sizeof abs_path, "%s", path);
    o += sprintf(o, "file://");
#else
    /* file:///C:/Users/...: forward slashes, and the drive's colon as it is */
    if (!_fullpath(abs_path, path, sizeof abs_path))
        snprintf(abs_path, sizeof abs_path, "%s", path);
    for (char* c = abs_path; *c; ++c)
        if (*c == '\\')
            *c = '/';
    o += sprintf(o, "file:///");
#endif
    for (const unsigned char* c = (const unsigned char*)abs_path; *c && o < url + sizeof url - 4; ++c)
        o += isalnum(*c) || strchr("/-_.~" PLAT_URL_KEEP, *c) ? sprintf(o, "%c", *c) : sprintf(o, "%%%02X", *c);
    if (!SDL_OpenURL(url))
        rt_log("[shell] cannot open %s: %s\n", url, SDL_GetError());
}

/* the plug-ins' names, without .rez, .zip, .evn, .evo or .ev, as up to two lines (nlines) that fit in w: what does not
 * fit is counted on the last */
static void name_lines(TFont* f, int w, char lines[2][256], int nlines)
{
    lines[0][0] = lines[1][0] = 0;
    int line = 0, shown = 0, total = ed_count(ed.chosen), last = nlines - 1;
    for (int i = 0; i < ed.navail; ++i)
    {
        if (!ed.chosen[i])
            continue;
        char nm[256];
        snprintf(nm, sizeof nm, "%s", ed.avail[i]);
        char* dot = strrchr(nm, '.');
        if (dot && dot != nm && (!strcasecmp(dot, ".rez") || !strcasecmp(dot, ".zip") || !strcasecmp(dot, ".evn")
                || !strcasecmp(dot, ".evo") || !strcasecmp(dot, ".ev")))
            *dot = 0;
        for (; line < nlines; ++line)
        {
            char try_[600];
            snprintf(try_, sizeof try_, "%s%s%s", lines[line], lines[line][0] ? ", " : "", nm);
            char more[32] = "";
            if (line == last && shown + 1 < total)
                snprintf(more, sizeof more, " +%d", total - shown - 1);
            char with[640];
            snprintf(with, sizeof with, "%s%s", try_, more);
            if (text_w(f, with) <= w || !lines[line][0])
            {
                snprintf(lines[line], sizeof lines[line], "%s", try_);
                ++shown;
                break;
            }
        }
        if (line >= nlines)
            break;
    }
    if (shown < total)
    {
        size_t l = strlen(lines[last]);
        snprintf(lines[last] + l, sizeof lines[last] - l, " +%d", total - shown);
    }
}

/* a button that can't be pressed now */
static void button_off(int x, int y, int w, int h, const char* label)
{
    frame(x, y, w, h, 2);
    TFont* f = tfont(sh.btn_font, R((float)sh.btn_font_sz), 0);
    text_center(f, x + 3, y + 3, w - 6, h - 6, label, sh.btn_grey);
}

/* the main menu: the plug-ins loaded, as one row under the left of the menu's art, level with
 * Settings and Controls under its right, so it keeps off the menu's own buttons (a TC's or a
 * plug-in's art puts them anywhere). left: the art's left; bottom: the screen's; stop: where
 * Settings starts. */
static void plugins_plate(int left, int bottom, int stop)
{
    int m = R(8), bh = R(24), y = bottom - m - bh, x = left + m;
    int lw = R(124), uw = R(80), buttons = ed.on ? m + lw + m + uw : 0;
    int w = stop - m - buttons - x;
    if (w > R(440))
        w = R(440);
    if (w < R(120))
        return;
    /* dark red, a little see-through, in a bright red line, the text bright red: the menu's two
     * colors (cölr 128's, so a plug-in's or a TC's own) */
    uint32_t dark = (sh.menu2 >> 1) & 0x7F7F7F, line = sh.menu1;
    fill(x, y, w, bh, dark, 200);
    fill(x, y, w, 1, line, 230), fill(x, y + bh - 1, w, 1, line, 230);
    fill(x, y + 1, 1, bh - 2, line, 230), fill(x + w - 1, y + 1, 1, bh - 2, line, 230);
    TFont* f = tfont(sh.menu_font, sh.menu_font_sz + 1, 0);
    TFont* fb = tfont(sh.menu_font, sh.menu_font_sz + 1, 1);
    int ty = y + (bh - f->ascent - f->descent) / 2, tx = x + R(8);
    text_at(fb, tx, ty, "Plug-ins:", sh.menu1);
    tx += text_w(fb, "Plug-ins:") + R(6);
    char lines[2][256];
    name_lines(f, x + w - R(8) - tx, lines, 1);
    text_at(f, tx, ty, ed_count(ed.chosen) ? lines[0] : "None", sh.menu1);
    if (!ed.on)
        return;
    int bx = x + w + m;
    button(W_PLUG_LOAD, bx, y, lw, bh, "Load Plug-ins", 1);
    if (ed_count(ed.chosen))
        button(W_PLUG_UNLOAD, bx + lw + m, y, uw, bh, "Unload", 1);
    else
        button_off(bx + lw + m, y, uw, bh, "Unload");
}

#define PL_PER_PAGE 10

static void plugins_panel(void)
{
    int pages = (ed.navail + PL_PER_PAGE - 1) / PL_PER_PAGE;
    if (pages < 1)
        pages = 1;
    if (ed.page >= pages)
        ed.page = pages - 1;
    int first = ed.page * PL_PER_PAGE, rows = ed.navail - first < PL_PER_PAGE ? ed.navail - first : PL_PER_PAGE;
    int rh = R(24), pw = R(480), body = ed.navail ? rows * rh : R(72);
    int ph = R(76) + body + R(30) + (pages > 1 ? R(24) : 0) + R(48);
    int px = (sh.cw - pw) / 2, py = (sh.ch - ph) / 2;
    frame(px, py, pw, ph, 4);
    wid_add(W_MODAL, px, py, pw, ph);
    TFont* title = tfont(sh.btn_font, R((float)sh.btn_font_sz + 4), 1);
    TFont* f = tfont(sh.intf_font, R((float)sh.intf_font_sz), 0);
    TFont* s = tfont(sh.intf_font, R((float)sh.intf_sub_sz), 0);
    text_center(title, px, py + R(10), pw, R(24), "PLUG-INS", sh.bright);
    fill(px + R(20), py + R(38), pw - R(40), 1, sh.menu2, 255);
    char line[1300];
    snprintf(line, sizeof line, "For %s. Nova reads them as it starts: the game restarts, same pilot.", ed.name);
    text_center(s, px, py + R(44), pw, R(16), line, sh.dim);
    int y = py + R(68), ix = px + R(16), iw = pw - R(32);
    if (!ed.navail)
    {
        snprintf(line, sizeof line, "No plug-ins for %s yet. Put them in its Plugins folder:", ed.name);
        text_center(f, px, y + R(8), pw, R(20), line, sh.list_text);
        char where[1100];
        const char* home = getenv("HOME");
        size_t hl = home ? strlen(home) : 0;
        snprintf(where, sizeof where, "%s%s/Plugins", hl && !strncmp(ed.dir, home, hl) ? "~" : "",
            hl && !strncmp(ed.dir, home, hl) ? ed.dir + hl : ed.dir);
        text_center(s, px, y + R(34), pw, R(18), where, sh.menu1);
    }
    for (int i = 0; i < rows; ++i)
    {
        int k = first + i;
        char p[1400], note[32];
        PlatStat st;
        snprintf(p, sizeof p, "%s/%s", ed.src[k], ed.avail[k]);
        if (plat_stat(p, &st) && st.is_dir)
            snprintf(note, sizeof note, "folder");
        else
        {
            double kb = (double)(plat_stat(p, &st) ? st.size : 0) / 1024.0;
            if (kb < 1024.0)
                snprintf(note, sizeof note, "%.0f KB", kb < 1.0 ? 1.0 : kb);
            else
                snprintf(note, sizeof note, "%.1f MB", kb / 1024.0);
        }
        checkbox_row(W_PL_ROW + k, ix, y + i * rh, iw, rh - R(2), ed.avail[k], note, ed.pick[k]);
    }
    y += body + R(6);
    if (pages > 1)
    {
        snprintf(line, sizeof line, "Page %d of %d", ed.page + 1, pages);
        text_center(s, px, y, pw, R(20), line, sh.dim);
        if (ed.page > 0)
            button(W_PL_PREV, px + pw / 2 - R(120), y, R(40), R(20), "<", 1);
        if (ed.page + 1 < pages)
            button(W_PL_NEXT, px + pw / 2 + R(80), y, R(40), R(20), ">", 1);
        y += R(24);
    }
    int changed = 0;
    for (int i = 0; i < ed.navail; ++i)
        changed |= !ed.pick[i] != !ed.chosen[i];
    int bh = R(26), by = py + ph - bh - R(14);
    if (changed)
        button(W_PL_APPLY, px + R(16), by, R(150), bh, "Restart with these", 1);
    else
        button_off(px + R(16), by, R(150), bh, "Restart with these");
    button(W_PL_FOLDER, px + (pw - R(130)) / 2, by, R(130), bh, "Show Folder", 1);
    button(W_CLOSE, px + pw - R(16) - R(96), by, R(96), bh, "Cancel", 1);
    (void)f;
}

/* --- the canvas ----------------------------------------------------------------------------------- */
/* The canvas: the game's frame and user32_canvas_extra (the side panel's width, and the columns cut
 * off the game's to make it a multiple of 4). In space, the panel takes all of that; else the frame
 * is centered. */
static int panel_w(void) { return sh.side ? sh.cw - sh.lw : 0; }
static int frame_x(void) { return sh.screen == SCR_PLAY && sh.side ? panel_w() : (sh.cw - sh.lw) / 2; }

static void compose(void)
{
    int w = sh.lw, h = sh.lh, cw = w + user32_canvas_extra();
    size_t n = (size_t)cw * (size_t)h;
    if (n > sh.ccap)
    {
        uint32_t* p = (uint32_t*)realloc(sh.cv, n * 4);
        if (!p)
            return;
        sh.cv = p, sh.ccap = n;
    }
    sh.cw = cw, sh.ch = h, sh.nwid = 0;
    int fx = frame_x();
    for (int y = 0; y < h; ++y)
    {
        uint32_t* row = sh.cv + (size_t)y * (size_t)cw;
        if (fx)
            memset(row, 0, (size_t)fx * 4);
        memcpy(row + fx, sh.last + (size_t)y * (size_t)w, (size_t)w * 4);
        if (cw - fx - w > 0)
            memset(row + fx + w, 0, (size_t)(cw - fx - w) * 4);
    }
    int m = R(8), bh = R(24);
    if (sh.screen == SCR_PLAY)
    {
        int sbx = fx + w - sh.sb, bw = (sh.sb - 3 * m) / 2;
        if (sh.side)
        {
            side_panel(h);
            status_below(sbx, h);
        }
        /* Settings and Controls: over the status bar's art, at its bottom */
        button(W_SETTINGS, sbx + m, h - m - bh, bw, bh, "Settings", 0);
        button(W_CONTROLS, sbx + 2 * m + bw, h - m - bh, bw, bh, "Controls", 0);
    }
    else if (sh.screen == SCR_MENU)
    {
        /* the main menu's art (1024 x 768, centered): one row at the screen's bottom (below the art,
         * when the screen is taller), Settings and Controls under its right edge, the plug-ins under
         * its left, out of the way of the art (a TC's runs right down to its bottom) */
        int ax = fx + (w - 1024) / 2, bw = R(92);
        int left = ax > fx ? ax : fx;
        int right = ax + 1024 < fx + w ? ax + 1024 : fx + w, bottom = h;
        button(W_SETTINGS, right - 2 * (bw + m), bottom - m - bh, bw, bh, "Settings", 1);
        button(W_CONTROLS, right - (bw + m), bottom - m - bh, bw, bh, "Controls", 1);
        plugins_plate(left, bottom, right - 2 * (bw + m));
    }
    if (sh.modal)
        modal_panel();
    user32_set_frame_rect(fx, 0, w, h);
}

static void show(void)
{
    compose();
    user32_present(sh.cv, sh.cw, sh.ch);
}

/* --- the panels' loop: the game waits inside its Flip ------------------------------------------- */
static void run_modal(void)
{
    if (sh.in_modal)
        return;
    sh.in_modal = 1;
    k32_clock_stop(1);
    user32_shell_cursor(1);
    rt_log("[shell] %s: the game waits\n", sh.modal == M_CONTROLS ? "Controls" : sh.modal == M_PLUGINS ? "Plug-ins" : "Settings");
    while (sh.modal)
    {
        user32_pump_once();
        show();
        gt_unlock();
        plat_sleep_ms(15);
        gt_lock();
    }
    k32_clock_stop(0);
    sh.in_modal = 0;
    user32_shell_cursor(sh.hover != W_NONE); /* over the button that opened it, or not */
    rt_log("[shell] closed: the game goes on\n");
}

static void activate(int id)
{
    if (id == W_SETTINGS)
        sh.modal = M_SETTINGS;
    else if (id == W_CONTROLS)
        sh.modal = M_CONTROLS;
    else if (id == W_CLOSE)
        sh.modal = M_NONE;
    else if (id == W_PLUG_LOAD)
    {
        int was[MAX_PLUG], nwas = ed.navail;
        char* names[MAX_PLUG];
        for (int i = 0; i < nwas; ++i)
            was[i] = ed.chosen[i], names[i] = strdup(ed.avail[i]);
        ed_list(); /* what's there now: the chosen marks follow the names */
        for (int i = 0; i < ed.navail; ++i)
        {
            ed.chosen[i] = 0;
            for (int k = 0; k < nwas; ++k)
                if (was[k] && !strcmp(names[k], ed.avail[i]))
                    ed.chosen[i] = 1;
            ed.pick[i] = ed.chosen[i];
        }
        for (int i = 0; i < nwas; ++i)
            free(names[i]);
        ed.page = 0;
        sh.modal = M_PLUGINS;
    }
    else if (id == W_PLUG_UNLOAD)
    {
        memset(ed.pick, 0, sizeof ed.pick);
        ed_write(ed.pick);
        ed_restart();
    }
    else if (id == W_PL_APPLY)
    {
        ed_write(ed.pick);
        ed_restart();
    }
    else if (id == W_PL_FOLDER)
    {
        char d[1100];
        snprintf(d, sizeof d, "%s/Plugins", ed.dir);
        open_folder(d);
    }
    else if (id == W_PL_PREV && ed.page > 0)
        --ed.page;
    else if (id == W_PL_NEXT)
        ++ed.page;
    else if (id >= W_PL_ROW && id < W_PL_ROW + ed.navail)
        ed.pick[id - W_PL_ROW] = !ed.pick[id - W_PL_ROW];
    else if (id == W_OPT_FULL)
        user32_request_display(2);
    else if (id == W_OPT_SIDE)
    {
        sh.set_side = !sh.set_side;
        json_save_bool("side_panel", sh.set_side);
    }
    else if (id == W_OPT_SOUND)
    {
        sh.set_mute = !sh.set_mute;
        wave_mute(sh.set_mute);
        json_save_bool("mute", sh.set_mute);
    }
    else if (id >= W_SHORT && id < W_SHORT + N_SHORTCUTS)
    {
        int dik = (int)(int16_t)rd16(SHORTCUTS[id - W_SHORT].at), sc = input_scancode_of_dik(dik);
        rt_log("[shell] shortcut %s: key %s\n", SHORTCUTS[id - W_SHORT].name, sc ? SDL_GetScancodeName((SDL_Scancode)sc) : "(none)");
        if (sc)
            user32_tap_key(sc);
    }
}

/* --- input: the canvas's mouse, and keys, before the game ------------------------------------------ */
static int in_side_panel(int x) { return sh.screen == SCR_PLAY && sh.side && x < panel_w(); }

/* --- mouse steering (host-side; stock Nova flies on the keyboard alone) --------------------------------
 * The manual's flight controls are all keys, and the decompiled code reads no mouse for turning. The
 * host adds it: during flight, the cursor's place over the game canvas holds the turn keys - the
 * outer bands of the canvas are the left and right turn keys (DIK 0xCB, 0xCD, as the Controls screen
 * binds them), the middle is neither. It is an overlay over the key state (input_steer,
 * user32_steer), so a physical arrow key still works, the cursor stays visible for clicking targets,
 * and letting go of a band lets go of the key. A screen change lets go of whatever it held.
 * EVN_MOUSE_STEER=0: off. */
#define STEER_BAND 12 /* per cent of the game's width, at each edge */

static void steer_apply(int l, int r)
{
    input_steer(l, r); /* both report only on a change */
    user32_steer(l, r);
}

/* x: a place over the canvas in canvas pixels, or -1 for none */
static void steer_eval(int x)
{
    int l = 0, r = 0;
    static int env = -1;
    if (env < 0)
    {
        const char* e = getenv("EVN_MOUSE_STEER");
        env = !(e && *e && e[0] == '0');
    }
    if (env && sh.on && sh.screen == SCR_PLAY && !sh.modal && !in_side_panel(x) && sh.lw > 0 && x >= 0)
    {
        int fx = frame_x(), gx = x - fx;
        if (gx >= 0 && gx < sh.lw)
        {
            if (gx * 100 < sh.lw * STEER_BAND)
                l = 1;
            else if (gx * 100 >= sh.lw * (100 - STEER_BAND))
                r = 1;
        }
    }
    steer_apply(l, r);
}

static int shell_mouse(int what, int x, int y, int button_no)
{
    if (!sh.on)
        return 0;
    unsigned bit = 1u << (button_no & 7);
    int id = wid_at(x, y);
    if (what == 0)
    {
        steer_eval(x);
        if (sh.game_down && !sh.modal) /* the game's drag */
            return 0;
        if (id != sh.hover)
        {
            sh.hover = id;
            if (sh.lw && !sh.in_modal)
                show(); /* the hover drawn now, should the game not draw for a while */
        }
        int fx = frame_x(), mine = sh.modal || id || in_side_panel(x);
        user32_shell_cursor(mine || (sh.lw && (x < fx || x >= fx + sh.lw)));
        return mine;
    }
    if (what == 1)
    {
        if (sh.modal || id || in_side_panel(x))
        {
            sh.took |= bit;
            if (button_no == SDL_BUTTON_LEFT)
                sh.press = id;
            return 1;
        }
        sh.game_down |= bit;
        return 0;
    }
    if (!(sh.took & bit)) /* its down was the game's */
    {
        sh.game_down &= ~bit;
        return 0;
    }
    sh.took &= ~bit;
    if (button_no == SDL_BUTTON_LEFT)
    {
        int was = sh.press;
        sh.press = W_NONE;
        if (was && was == id && was != W_MODAL)
            activate(was);
    }
    return 1;
}

static int shell_key(int scancode, int mods, int down)
{
    if (sh.modal)
    {
        if (down && (scancode == SDL_SCANCODE_ESCAPE || scancode == SDL_SCANCODE_RETURN))
            sh.modal = M_NONE;
        return down; /* a key let go is the game's: it may have had it down */
    }
    return sh.prev_key ? sh.prev_key(scancode, mods, down) : 0;
}

static int shell_held(void) { return sh.modal != M_NONE; }

/* --- the screens --------------------------------------------------------------------------------- */
int shell_paced(void) { return !sh.on || sh.screen == SCR_MENU || sh.screen == SCR_PLAY; }

void shell_flip(Guest* g)
{
    if (!sh.on)
        return;
    uint32_t lo = rt_image_base + rt_image_text_rva, hi = lo + rt_image_text_size;
    uint32_t top = gt_self()->stack_hi, sig[64];
    int n = 0;
    for (uint32_t p = g->esp; p + 4 <= top && n < 64; p += 4)
    {
        uint32_t a = rd32(p);
        if (a < lo + 7 || a >= hi)
            continue;
        const uint8_t* c = (const uint8_t*)GUEST_PTR(a);
        if (c[-5] == 0xE8 || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) ||
            (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10))
            sig[n++] = a;
    }
    /* The game's main loop is called from 0x00416f2e (just below 0x004bc5f2): the return address
     * of what it calls names the screen. 0x00486bd7: the main menu; 0x00486bf0 and 0x00486e35: the
     * game (space, the intro's pages over it, and what opens from them); others (fades, the data
     * loading at 0x004aee6a / 0x00416e78, the splash): other. With the title music playing, the
     * menu is called through 0x004ab93a, one frame further down. A dialog with its own loop (New
     * Pilot) has no 0x00416f2e on the stack: the screen under it stays. */
    int screen = sh.screen;
    for (int i = 2; i < n; ++i)
        if (sig[i] == 0x004bc5f2)
        {
            uint32_t a = sig[i - 1], b = sig[i - 2];
            if (a == 0x00416f2e && b == 0x004ab93a && i >= 3) /* through the title music's call: under it */
                b = sig[i - 3];
            if (a == 0x00416f2e)
                screen = b == 0x00486bd7 ? SCR_MENU : b == 0x00486bf0 || b == 0x00486e35 ? SCR_PLAY : SCR_OTHER;
            else if (a == 0x00416e78 || a == 0x0041654f || (a >= 0x00416d00 && a < 0x00416f00))
                screen = SCR_OTHER;
            break;
        }
    if (screen != sh.screen)
    {
        rt_log("[shell] screen: %s\n", screen == SCR_MENU ? "main menu" : screen == SCR_PLAY ? "the game" : "other");
        sh.hover = sh.press = W_NONE;
        steer_apply(0, 0); /* the new screen's mouse is the game's: no turning from a band */
    }
    sh.screen = screen;
}

/* present.c's headless path (2026-12-24): the shell is not drawn, but it must still know the
 * frame's size - the steering bands and the mouse mapping are computed from sh.lw/sh.lh/sh.cw.
 * The geometry compose() would set, without the pixels: enough for scripted mouse steering. */
void shell_headless(const uint32_t* px, int w, int h)
{
    (void)px;
    if (!sh.on)
        return;
    sh.lw = w, sh.lh = h;
    sh.cw = w + user32_canvas_extra(), sh.ch = h;
}

void shell_present(const uint32_t* px, int w, int h)
{
    if (!sh.on)
    {
        user32_present(px, w, h);
        return;
    }
    size_t n = (size_t)w * (size_t)h;
    if (n > sh.lcap)
    {
        uint32_t* p = (uint32_t*)realloc(sh.last, n * 4);
        if (!p)
            return;
        sh.last = p, sh.lcap = n;
    }
    memcpy(sh.last, px, n * 4);
    sh.lw = w, sh.lh = h;
    show();
    if (sh.modal)
        run_modal();
}

/* the player switched between full screen and a window (Cmd+F, Settings): the next start opens the
 * same way, and the launcher's Display shows it */
static void shell_display(int full) { json_save_bool("window", !full); }

/* --- start ------------------------------------------------------------------------------------------ */
static float read_ui_scale(const char* game_guest)
{
    char g[300], p[1024];
    snprintf(g, sizeof g, "%s\\ddraw.ini", game_guest);
    char* s = vfs_host_path(g, p, sizeof p) ? read_file(p, NULL) : NULL;
    float ui = 1.0f;
    int in_section = 0;
    for (char* line = s ? strtok(s, "\r\n") : NULL; line; line = strtok(NULL, "\r\n"))
    {
        while (*line == ' ' || *line == '\t')
            ++line;
        if (*line == '[')
            in_section = !strncasecmp(line, "[EV Nova]", 9);
        else if (in_section && !strncasecmp(line, "ui_scale", 8))
        {
            const char* v = strchr(line, '=');
            if (v && atof(v + 1) >= 0.5)
                ui = (float)atof(v + 1);
        }
    }
    free(s);
    return ui;
}

void shell_init(const char* game_guest, int argc, char** argv)
{
    if (rt_image_timestamp != CE_R4 && rt_image_timestamp != CE_R5)
    {
        rt_log("[shell] not Community Edition r4 or r5: no side panel or buttons\n");
        return;
    }
    sh.on = 1;
    ed.argc = argc, ed.argv = argv;
    ed_setup(game_guest);
    sh.ui = read_ui_scale(game_guest);
    game_guest = g_files_guest; /* the game's data: a TC's own */
    /* settings.json: in the player's folder, else beside the game's (EVN_SETTINGS: another file) */
    char gd[1024];
    if (getenv("EVN_SETTINGS"))
        snprintf(sh.settings, sizeof sh.settings, "%s", getenv("EVN_SETTINGS"));
    else if (ed.on)
        snprintf(sh.settings, sizeof sh.settings, "%s/settings.json", ed.root);
    else if (vfs_host_path(game_guest, gd, sizeof gd))
    {
        size_t len = strlen(gd);
        while (len > 1 && (gd[len - 1] == '/' || gd[len - 1] == '\\'))
            gd[--len] = 0;
        char* cut = strrchr(gd, '/');
        if (cut)
            *cut = 0;
        else
            strcpy(gd, ".");
        snprintf(sh.settings, sizeof sh.settings, "%s/settings.json", gd);
    }
    char* set = read_file(sh.settings, NULL);
    sh.set_side = json_bool(set, "side_panel", 1);
    sh.set_mute = json_bool(set, "mute", 0);
    /* the launcher's Display choices: a window or full screen, and the zoom */
    float z = json_num(set, "zoom", 0.0f);
    user32_set_windowed(json_bool(set, "window", 0));
    free(set);
    sh.side_at_start = sh.set_side;
    /* The zoom: the screen's pixels to one of the game's. Auto (0, the default) is the screen's own
     * density — unless the display is taller than the game's menus, in which case a recommended zoom
     * is computed below so the game stays near its 1024 x 768 design size instead of shrinking to
     * fit the whole panel. 1 gives it every pixel (3840 x 2160), so it shows more of space,
     * everything at half the size; 2 or 3 enlarge it on a screen that has no density of its own.
     * The game is kept at least 1024 x 768, its menus' size. CE's ui_scale (ddraw.ini) can't stand
     * in for a zoom: it enlarges the dialogs, the status bar and every font, but not the main menu's
     * art, which its text then overlaps. EVN_ZOOM sets the zoom (a test run's); EVN_SCREEN gives the
     * game that size, at the screen's own density. EVN_UI_SCALE sets ui_scale. */
    const char* ze = getenv("EVN_ZOOM");
    if (ze && *ze)
        z = (float)atof(ze);
    if (z < 1.0f || z > 8.0f || getenv("EVN_SCREEN"))
        z = 0.0f;
    user32_set_zoom(z);
    uint32_t gw, gh, ghz;
    user32_desktop_mode(&gw, &gh, &ghz);
    /* Auto-recommended size (2026-12-24): when nothing sets a zoom — no settings.json zoom, no
     * EVN_ZOOM, no EVN_SCREEN — recommend one that keeps the game near its 1024 x 768 menu size
     * instead of handing it the whole panel. EV Nova's art is 2001-era: on a 2026 display, giving
     * it every pixel shrinks ships, planets and text. The recommendation scales the game so its
     * logical height is about 768, the size its menus are designed for; on displays already that
     * short it is a no-op. An explicit zoom (settings.json or EVN_ZOOM) always wins. */
    if (z == 0.0f && gw > 0 && gh > 0 && !getenv("EVN_SCREEN"))
    {
        float rec = user32_display_density() * fmaxf(1.0f, (float)gh / 768.0f);
        if (rec > 8.0f)
            rec = 8.0f;
        if (rec > 1.0f)
        {
            user32_set_zoom(rec);
            user32_desktop_mode(&gw, &gh, &ghz);
        }
    }
    sh.zoom = user32_zoom();
    /* The floor: the game is kept at least this large - its menus are designed at 1024 x 768, and
     * below that they clip - so a zoom that would take it under is pulled back. EVN_MIN_W and
     * EVN_MIN_H lower it: on a short, wide screen (5120 x 1440) the 768 floor caps the zoom near
     * 1.87; a lower floor lets the zoom stand, at the price of the menus clipping. */
    int min_w = 1024, min_h = 768;
    const char* mw = getenv("EVN_MIN_W"), *mh = getenv("EVN_MIN_H");
    if (mw && atoi(mw) > 0)
        min_w = atoi(mw);
    if (mh && atoi(mh) > 0)
        min_h = atoi(mh);
    if (sh.zoom > 1.0f && gw && gh && (gw < (uint32_t)min_w || gh < (uint32_t)min_h))
    {
        float k = fmaxf((float)min_w / (float)gw, (float)min_h / (float)gh);
        sh.zoom = fmaxf(1.0f, sh.zoom / k);
        user32_set_zoom(sh.zoom);
    }
    float ui_file = sh.ui;
    const char* us = getenv("EVN_UI_SCALE");
    if (us && atof(us) >= 0.5)
        sh.ui = (float)atof(us);
    if (sh.ui != ui_file)
    {
        char v[32];
        snprintf(v, sizeof v, "%.2f", (double)sh.ui);
        evn_ini_override("EV Nova", "ui_scale", v);
    }
    sh.sb = R(194);
    const char* env = getenv("EVN_SIDE_PANEL");
    int want = env && *env ? *env != '0' : sh.set_side;
    uint32_t sw, shh;
    user32_screen_size(&sw, &shh);
    /* the game's menus are 1024 wide: room for those, and the panel */
    if (want && (int)sw - sh.sb >= 1024)
    {
        sh.side = sh.sb;
        user32_reserve_width(sh.side);
    }
    rt_log("[shell] screen %u x %u at zoom %.2f%s, %s, ui_scale %.2f: %s\n", sw, shh, (double)sh.zoom,
        z > 0.0f ? "" : " (the screen's own)", user32_is_windowed() ? "a window" : "full screen", (double)sh.ui,
        sh.side ? "a side panel in space" : want ? "too narrow for the side panel" : "no side panel");
    load_look(game_guest);
    if (sh.side)
        load_status_art(game_guest);
    wave_mute(sh.set_mute);
    user32_canvas_mouse = shell_mouse;
    user32_on_display = shell_display;
    sh.prev_key = user32_key_hook;
    user32_key_hook = shell_key;
    user32_input_held = shell_held;
}
