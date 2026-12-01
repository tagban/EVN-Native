/* Fonts by name (fonts.h).
 *
 * EV Nova names its fonts. The code asks for Geneva (most text) and Times (big titles); the data
 * files name the rest (the cölr resource: Charcoal for Nova's buttons), and a plug-in or a total
 * conversion can name any font at all. Some names come as lists to try in turn
 * ("Geneva,Arial,Verdana,Helvetica"). Each name, in order:
 *   1. a font file in Nova Plug-ins or Nova Files, at any depth, whose family is that name: how a
 *      plug-in or TC brings its own font (on Windows the player had to install it by hand);
 *   2. one of the classic Mac and Windows names (Geneva, Charcoal, Times, Courier, Arial...): the
 *      open font built into the engine for it (third_party/fonts), so the game looks the same on
 *      every platform and needs nothing installed;
 *   3. a font installed on this computer with that family (desktop; the fonts there are looked
 *      through the first time a name gets this far).
 * No name found: DejaVu Sans, as Windows falls back to Arial.
 *
 * EVN_MAC_FONTS=1 answers Geneva and Charcoal with Community Edition's Geneva.ttf and Charcoal.ttf
 * from the game folder instead, as CE does on Windows once they are installed.
 *
 * Names match as Windows matches them, ignoring case, spaces and underscores ("Lucida_Grande"),
 * against a font's family (name IDs 1 and 16) or its full name (ID 4). Folder scans read only each
 * file's table directory and its name, OS/2 and head tables; a file is read whole when first used. */
#define STB_TRUETYPE_IMPLEMENTATION
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma clang diagnostic pop
#undef STB_TRUETYPE_IMPLEMENTATION /* fonts.h includes it again, for the declarations */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include "fonts.h"
#include "plat.h"
#include "runtime.h"
#include "vfile.h"
#include "vfs.h"

/* --- the built-in fonts (third_party/fonts) -------------------------------------------------------- */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const unsigned char F_SANS[] = {
#embed "../../third_party/fonts/DejaVuSans.ttf"
};
static const unsigned char F_SANS_BOLD[] = {
#embed "../../third_party/fonts/DejaVuSans-Bold.ttf"
};
static const unsigned char F_DISPLAY[] = {
#embed "../../third_party/fonts/DejaVuSansCondensed-Bold.ttf"
};
static const unsigned char F_SERIF[] = {
#embed "../../third_party/fonts/Tinos-Regular.ttf"
};
static const unsigned char F_SERIF_BOLD[] = {
#embed "../../third_party/fonts/Tinos-Bold.ttf"
};
static const unsigned char F_MONO[] = {
#embed "../../third_party/fonts/DejaVuSansMono.ttf"
};
#pragma clang diagnostic pop

enum { SANS, SANS_BOLD, DISPLAY, SERIF, SERIF_BOLD, MONO, N_BUILTIN };

static const struct
{
    const unsigned char* data;
    const char* name;
} BUILTIN[N_BUILTIN] = {
    { F_SANS, "DejaVu Sans" },        { F_SANS_BOLD, "DejaVu Sans Bold" }, { F_DISPLAY, "DejaVu Sans Condensed Bold" },
    { F_SERIF, "Tinos" },             { F_SERIF_BOLD, "Tinos Bold" },      { F_MONO, "DejaVu Sans Mono" },
};

static GFace g_builtin[N_BUILTIN];

/* The classic names and the built-in face for each, regular and bold (-1: the regular, emboldened).
 * Charcoal and Chicago are bold faces already, as the Mac's were. */
static const struct Classic
{
    const char* family;
    int regular, bold;
} CLASSIC[] = {
    { "Geneva", SANS, SANS_BOLD }, /* the game's text */
    { "Helvetica", SANS, SANS_BOLD },
    { "Arial", SANS, SANS_BOLD },
    { "Verdana", SANS, SANS_BOLD },
    { "Lucida Grande", SANS, SANS_BOLD },
    { "Tahoma", SANS, SANS_BOLD },
    { "MS Sans Serif", SANS, SANS_BOLD },
    { "MS Shell Dlg", SANS, SANS_BOLD },
    { "System", SANS, SANS_BOLD },
    { "DejaVu Sans", SANS, SANS_BOLD },
    { "Charcoal", DISPLAY, DISPLAY }, /* Nova's buttons, named in its data */
    { "Chicago", DISPLAY, DISPLAY },
    { "Times", SERIF, SERIF_BOLD }, /* the game's titles */
    { "Times New Roman", SERIF, SERIF_BOLD },
    { "New York", SERIF, SERIF_BOLD },
    { "Palatino", SERIF, SERIF_BOLD },
    { "Tinos", SERIF, SERIF_BOLD },
    { "Monaco", MONO, -1 },
    { "Courier", MONO, -1 },
    { "Courier New", MONO, -1 },
    { "DejaVu Sans Mono", MONO, -1 },
};

/* EVN_MAC_FONTS: CE's Geneva and Charcoal */
static GFace g_mac[2];

/* --- names ----------------------------------------------------------------------------------------- */
#define KEY 64

/* a name as it is compared: lowercase letters and digits only */
static void key_of(const char* s, size_t n, char out[KEY])
{
    size_t k = 0;
    for (size_t i = 0; i < n && s[i] && k < KEY - 1; ++i)
    {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            out[k++] = (char)c;
    }
    out[k] = 0;
}

static const struct Classic* classic(const char* key)
{
    char k[KEY];
    for (size_t i = 0; i < sizeof CLASSIC / sizeof *CLASSIC; ++i)
    {
        key_of(CLASSIC[i].family, strlen(CLASSIC[i].family), k);
        if (!strcmp(k, key))
            return &CLASSIC[i];
    }
    return NULL;
}

/* --- font files in folders ------------------------------------------------------------------------ */
typedef struct FontFile
{
    char family[KEY];         /* name ID 1, as written */
    char k1[KEY], k16[KEY], k4[KEY]; /* family, typographic family, full name: keys */
    char* path;
    int index, weight, width, italic, failed;
    GFace* face; /* once used */
    struct FontFile* next;
} FontFile;

static FontFile* g_folder_fonts; /* Nova Plug-ins, Nova Files */
static FontFile* g_system_fonts;
static int g_system_scanned;

static uint32_t be32(const unsigned char* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static unsigned be16(const unsigned char* p) { return (unsigned)(p[0] << 8 | p[1]); }

static int read_at(VfFile* f, int64_t off, void* buf, uint32_t n)
{
    return vf_seek(f, off, 0) == off && vf_read(f, buf, n) == (int64_t)n;
}

/* a name record's text, its printable ASCII only: UTF-16BE (Unicode, Windows) or Mac Roman */
static void name_text(const unsigned char* s, unsigned n, int utf16, char out[KEY])
{
    int k = 0;
    for (unsigned i = 0; i + (utf16 ? 1u : 0u) < n && k < KEY - 1; i += utf16 ? 2 : 1)
    {
        unsigned c = utf16 ? be16(s + i) : s[i];
        if (c >= 0x20 && c < 0x7F)
            out[k++] = (char)c;
    }
    out[k] = 0;
}

/* one face of a font file: its names and style */
static void scan_face(VfFile* fp, uint32_t off, const char* path, int index, FontFile** list)
{
    unsigned char h[12], dir[16 * 64], b[64];
    if (!read_at(fp, off, h, 12))
        return;
    uint32_t v = be32(h);
    if (v != 0x00010000u && v != 0x4F54544Fu /* OTTO */ && v != 0x74727565u /* true */)
        return;
    unsigned nt = be16(h + 4);
    if (nt > 64)
        nt = 64;
    if (!read_at(fp, off + 12, dir, 16 * nt))
        return;
    uint32_t name_off = 0, name_len = 0, os2_off = 0, os2_len = 0, head_off = 0;
    for (unsigned i = 0; i < nt; ++i)
    {
        const unsigned char* e = dir + 16 * i;
        uint32_t t = be32(e), o = be32(e + 8), l = be32(e + 12);
        if (t == 0x6E616D65u) /* name */
            name_off = o, name_len = l;
        else if (t == 0x4F532F32u) /* OS/2 */
            os2_off = o, os2_len = l;
        else if (t == 0x68656164u) /* head */
            head_off = o;
    }
    if (!name_off || name_len < 6 || name_len > (1u << 20))
        return;
    FontFile ff;
    memset(&ff, 0, sizeof ff);
    ff.weight = 400, ff.width = 5;
    if (os2_off && os2_len >= 64 && read_at(fp, os2_off, b, 64))
    {
        ff.weight = (int)be16(b + 4), ff.width = (int)be16(b + 6);
        ff.italic = be16(b + 62) & 1;
        if ((be16(b + 62) & 0x20) && ff.weight < 600)
            ff.weight = 700;
    }
    if (head_off && read_at(fp, head_off + 44, b, 2))
    {
        if ((be16(b) & 1) && ff.weight < 600)
            ff.weight = 700;
        if (be16(b) & 2)
            ff.italic = 1;
    }
    unsigned char* nm = (unsigned char*)malloc(name_len);
    if (!read_at(fp, name_off, nm, name_len))
    {
        free(nm);
        return;
    }
    /* each name from the record that reads best: Windows English, then Unicode, then Mac Roman */
    char f1[KEY] = "", f16[KEY] = "", f4[KEY] = "";
    int p1 = 0, p16 = 0, p4 = 0;
    unsigned count = be16(nm + 2), so = be16(nm + 4);
    for (unsigned i = 0; i < count && 6 + 12 * (i + 1) <= name_len; ++i)
    {
        const unsigned char* r = nm + 6 + 12 * i;
        unsigned pid = be16(r), eid = be16(r + 2), lang = be16(r + 4), id = be16(r + 6), len = be16(r + 8), o = be16(r + 10);
        if (so + o + len > name_len)
            continue;
        int pri = pid == 3 && (eid == 1 || eid == 10) ? (lang == 0x409 ? 4 : 2) : pid == 0 ? 3 : pid == 1 && eid == 0 ? (lang == 0 ? 2 : 1) : 0;
        if (!pri)
            continue;
        char* out = id == 1 ? f1 : id == 16 ? f16 : id == 4 ? f4 : NULL;
        int* best = id == 1 ? &p1 : id == 16 ? &p16 : id == 4 ? &p4 : NULL;
        if (out && pri > *best)
            *best = pri, name_text(nm + so + o, len, pid != 1, out);
    }
    free(nm);
    if (!f1[0] && !f16[0])
        return;
    snprintf(ff.family, sizeof ff.family, "%s", f1[0] ? f1 : f16);
    key_of(f1, KEY, ff.k1), key_of(f16, KEY, ff.k16), key_of(f4, KEY, ff.k4);
    FontFile* f = (FontFile*)malloc(sizeof *f);
    *f = ff;
    f->path = strdup(path);
    f->index = index;
    f->next = *list;
    *list = f;
}

static void scan_file(const char* path, FontFile** list)
{
    VfFile* fp = vf_open(path, PLAT_READ);
    if (!fp)
        return;
    unsigned char h[12];
    if (read_at(fp, 0, h, 12))
    {
        if (be32(h) == 0x74746366u) /* ttcf: a collection */
        {
            uint32_t n = be32(h + 8);
            if (n > 256)
                n = 256;
            unsigned char* offs = (unsigned char*)malloc(4 * n + 1);
            if (read_at(fp, 12, offs, 4 * n))
                for (uint32_t i = 0; i < n; ++i)
                    scan_face(fp, be32(offs + 4 * i), path, (int)i, list);
            free(offs);
        }
        else
            scan_face(fp, 0, path, 0, list);
    }
    vf_close(fp);
}

static int font_ext(const char* name)
{
    const char* dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".ttf") || !strcasecmp(dot, ".otf") || !strcasecmp(dot, ".ttc") || !strcasecmp(dot, ".otc"));
}

static void scan_dir(const char* path, int depth, FontFile** list)
{
    VfDir* d = vf_dir_open(path); /* a zipped TC's too */
    if (!d)
        return;
    for (const char* e; (e = vf_dir_next(d));)
    {
        if (e[0] == '.')
            continue;
        char p[1024];
        PlatStat st;
        if (snprintf(p, sizeof p, "%s%c%s", path, plat_path_sep, e) >= (int)sizeof p || !vf_stat(p, &st))
            continue;
        if (st.is_dir)
        {
            if (depth < 6)
                scan_dir(p, depth + 1, list);
        }
        else if (font_ext(e))
            scan_file(p, list);
    }
    vf_dir_close(d);
}

static int count_faces(const FontFile* f)
{
    int n = 0;
    for (; f; f = f->next)
        ++n;
    return n;
}

static void scan_home(const char* sub, FontFile** list)
{
    const char* home = getenv("HOME");
    char p[1024];
    if (home && snprintf(p, sizeof p, "%s%s", home, sub) < (int)sizeof p)
        scan_dir(p, 0, list);
}

/* the fonts installed on this computer, the first time a name needs them */
static void scan_system(void)
{
    g_system_scanned = 1;
#if defined(_WIN32)
    char p[1024];
    if (getenv("WINDIR") && snprintf(p, sizeof p, "%s\\Fonts", getenv("WINDIR")) < (int)sizeof p)
        scan_dir(p, 0, &g_system_fonts);
    if (getenv("LOCALAPPDATA") && snprintf(p, sizeof p, "%s\\Microsoft\\Windows\\Fonts", getenv("LOCALAPPDATA")) < (int)sizeof p)
        scan_dir(p, 0, &g_system_fonts);
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    /* none: the mobile builds carry what they use */
#elif defined(__APPLE__)
    scan_dir("/System/Library/Fonts", 0, &g_system_fonts);
    scan_dir("/Library/Fonts", 0, &g_system_fonts);
    scan_home("/Library/Fonts", &g_system_fonts);
#elif defined(__ANDROID__)
    /* none: as on iOS */
#else
    scan_dir("/usr/share/fonts", 0, &g_system_fonts);
    scan_dir("/usr/local/share/fonts", 0, &g_system_fonts);
    scan_home("/.local/share/fonts", &g_system_fonts);
    scan_home("/.fonts", &g_system_fonts);
#endif
    (void)scan_home;
    rt_log("[font] %d faces installed on this computer\n", count_faces(g_system_fonts));
}

/* the face in a list that answers a key best: upright, nearest the weight asked for, normal width */
static FontFile* find_file(FontFile* list, const char* key, int bold)
{
    FontFile* best = NULL;
    int best_score = 0;
    for (FontFile* f = list; f; f = f->next)
    {
        if (f->failed || (strcmp(f->k1, key) && strcmp(f->k16, key) && strcmp(f->k4, key)))
            continue;
        int w = f->weight - (bold ? 700 : 400);
        int score = (f->italic ? 10000 : 0) + (w < 0 ? -w : w) + 50 * abs(f->width - 5) + (strcmp(f->k1, key) ? 1 : 0);
        if (!best || score < best_score)
            best = f, best_score = score;
    }
    return best;
}

/* --- faces ----------------------------------------------------------------------------------------- */
static int face_init(GFace* g, const unsigned char* data, int index, const char* name)
{
    int off = stbtt_GetFontOffsetForIndex(data, index);
    if (off < 0 || !stbtt_InitFont(&g->info, data, off))
        return 0;
    unsigned char* d = (unsigned char*)data;
    uint32_t os2 = stbtt__find_table(d, (uint32_t)off, "OS/2"), hhea = stbtt__find_table(d, (uint32_t)off, "hhea");
    uint32_t head = stbtt__find_table(d, (uint32_t)off, "head"), post = stbtt__find_table(d, (uint32_t)off, "post");
    g->data = data;
    snprintf(g->name, sizeof g->name, "%s", name);
    g->avg_units = os2 ? ttSHORT(d + os2 + 2) : 0;
    g->max_units = hhea ? ttUSHORT(d + hhea + 10) : 0;
    g->units_per_em = head ? ttUSHORT(d + head + 18) : 2048;
    g->fixed = post ? ttULONG(d + post + 12) != 0 : 0;
    g->bold = (os2 && ttUSHORT(d + os2 + 4) >= 600) || (head && (ttUSHORT(d + head + 44) & 1));
    return 1;
}

static GFace* file_face(FontFile* f)
{
    if (f->face || f->failed)
        return f->face;
    size_t n = 0;
    unsigned char* data = vf_load(f->path, &n);
    GFace* g = (GFace*)calloc(1, sizeof *g);
    char name[KEY + 16];
    snprintf(name, sizeof name, "%s%s", f->family, f->weight >= 600 ? " Bold" : "");
    if (!data || !face_init(g, data, f->index, name))
    {
        rt_log("[font] %s: not a font this reads\n", f->path);
        free(data);
        free(g);
        f->failed = 1;
        return NULL;
    }
    rt_log("[font] %s from %s\n", g->name, f->path);
    return f->face = g;
}

static GFace* from_files(FontFile* list, const char* key, int bold)
{
    for (FontFile* f; (f = find_file(list, key, bold));)
        if (file_face(f))
            return f->face;
    return NULL;
}

/* one name, as a key: its face, or NULL */
static GFace* by_name(const char* key, int bold)
{
    GFace* g = from_files(g_folder_fonts, key, bold);
    if (g)
        return g;
    if (g_mac[0].data && !strcmp(key, "geneva"))
        return &g_mac[0];
    if (g_mac[1].data && !strcmp(key, "charcoal"))
        return &g_mac[1];
    const struct Classic* c = classic(key);
    if (c)
        return &g_builtin[bold && c->bold >= 0 ? c->bold : c->regular];
    if (!g_system_scanned)
        scan_system();
    return from_files(g_system_fonts, key, bold);
}

/* answers already given: name lists repeat, and fonts are made often */
#define CACHE 64
static struct
{
    char names[96];
    int bold;
    GFace* face;
} g_cache[CACHE];
static int g_ncache, g_next_slot;

GFace* font_face(const char* names, int bold, int* synth_bold)
{
    bold = !!bold;
    for (int i = 0; i < g_ncache; ++i)
        if (g_cache[i].bold == bold && !strcmp(g_cache[i].names, names))
        {
            *synth_bold = bold && !g_cache[i].face->bold;
            return g_cache[i].face;
        }
    GFace* face = NULL;
    for (const char* p = names; !face && *p;)
    {
        const char* comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        char key[KEY];
        key_of(p, n, key);
        if (key[0])
            face = by_name(key, bold);
        p += n + (comma != NULL);
    }
    if (!face)
        face = &g_builtin[bold ? SANS_BOLD : SANS];
    if (strlen(names) < sizeof g_cache[0].names)
    {
        int i = g_ncache < CACHE ? g_ncache++ : (g_next_slot++ % CACHE);
        strcpy(g_cache[i].names, names);
        g_cache[i].bold = bold, g_cache[i].face = face;
    }
    rt_log("[font] \"%s\"%s: %s%s\n", names, bold ? " bold" : "", face->name, bold && !face->bold ? ", emboldened" : "");
    *synth_bold = bold && !face->bold;
    return face;
}

int font_exists(const char* family)
{
    char key[KEY];
    key_of(family, strlen(family), key);
    return key[0] && by_name(key, 0) != NULL;
}

void font_families(int (*fn)(const char* family, void* ctx), void* ctx)
{
    for (size_t i = 0; i < sizeof CLASSIC / sizeof *CLASSIC; ++i)
        if (!fn(CLASSIC[i].family, ctx))
            return;
    for (FontFile* f = g_folder_fonts; f; f = f->next)
    {
        if (classic(f->k1))
            continue;
        FontFile* e = g_folder_fonts;
        while (e != f && strcmp(e->k1, f->k1))
            e = e->next;
        if (e == f && !fn(f->family, ctx)) /* the first file of its family */
            return;
    }
}

static void load_mac(GFace* g, const char* game_dir_guest, const char* name)
{
    char guest[300], host[1024];
    size_t n = 0;
    snprintf(guest, sizeof guest, "%s\\%s.ttf", game_dir_guest, name);
    unsigned char* data = vfs_host_path(guest, host, sizeof host) ? vf_load(host, &n) : NULL;
    if (data && face_init(g, data, 0, name))
        rt_log("[font] %s from %s (EVN_MAC_FONTS)\n", name, host);
    else
    {
        rt_log("[font] EVN_MAC_FONTS: no %s, so the built-in font\n", guest);
        free(data);
        memset(g, 0, sizeof *g);
    }
}

static char g_tc[300], g_tc_files[300];
void fonts_use_tc(const char* tc_guest, const char* files_guest)
{
    snprintf(g_tc, sizeof g_tc, "%s", tc_guest ? tc_guest : "");
    snprintf(g_tc_files, sizeof g_tc_files, "%s", files_guest ? files_guest : "");
}

void fonts_init(const char* game_dir_guest)
{
    for (int i = 0; i < N_BUILTIN; ++i)
        if (!face_init(&g_builtin[i], BUILTIN[i].data, 0, BUILTIN[i].name))
        {
            rt_log("[font] the built-in %s does not read\n", BUILTIN[i].name);
            abort();
        }
    /* a TC (fonts_use_tc): its plug-ins, its Nova Files (or the game's, as CE falls back), and the
     * font files at its top, where a TC puts the font its read-me asks to install */
    const char* plug = g_tc[0] ? g_tc : game_dir_guest;
    const char* files = g_tc[0] && g_tc_files[0] ? g_tc_files : game_dir_guest;
    const char* FOLDERS[] = { plug, files };
    for (size_t i = 0; i < 2; ++i)
    {
        char guest[300], host[1024];
        snprintf(guest, sizeof guest, "%s\\%s", FOLDERS[i], i ? "Nova Files" : "Nova Plug-ins");
        if (vfs_host_path(guest, host, sizeof host))
            scan_dir(host, 0, &g_folder_fonts);
    }
    if (g_tc[0])
    {
        char host[1024];
        if (vfs_host_path(g_tc, host, sizeof host))
            scan_dir(host, 6, &g_folder_fonts); /* its files only, not its folders */
    }
    if (g_folder_fonts)
        rt_log("[font] %d faces in Nova Plug-ins and Nova Files\n", count_faces(g_folder_fonts));
    const char* mac = getenv("EVN_MAC_FONTS");
    if (mac && *mac && strcmp(mac, "0"))
        load_mac(&g_mac[0], game_dir_guest, "Geneva"), load_mac(&g_mac[1], game_dir_guest, "Charcoal");
}
