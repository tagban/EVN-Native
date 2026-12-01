/* QuickTime for Windows, as EV Nova reaches it: QuickTime.qts, loaded by name by the QTML glue
 * library linked into the game (InitializeQTML at 0x4F15A0). The glue looks up three exports, and
 * every QuickTime function in the game is a stub that loads a selector into eax and jumps to
 * theQuickTimeDispatcher. The selector is (table << 16) | routine; the Movie Toolbox (table 2)
 * keeps the Mac's _MoviesDispatch routine numbers. The arguments are the function's own, cdecl
 * (the caller pops them), above the return address.
 *
 * QTML also carries the Mac Toolbox the game was written against, and the game still calls some of
 * it through the same dispatcher: the clock (GetDateTime, Microseconds - the game's frame timing),
 * QuickDraw's Random and NewRgn, the Memory Manager's BlockMove and MemError, StringToNum, DebugStr.
 * Those are real here; the routine numbers were worked out from how the game uses each one.
 *
 * Beyond that: QuickTime 7.4 for Gestalt, the Animation codec found, the Movie Toolbox entered.
 * Movies that are only sound (the music: .mp3, .m4a, .aif, .wav) open and play through music.c.
 * Movies with pictures (the bar's Holovid: "Race 1.mov"..., and any a plug-in or TC brings) are
 * decoded by movie.h and drawn into the game's own pixels: the game makes a GWorld over its frame
 * buffer (NewGWorldFromPtr), gives it to the movie with a box, starts it and calls MoviesTask each
 * frame; a full-screen movie also sets a track's transfer proc, called after each frame drawn. The
 * movie's clock is the game's (it stops while a shell panel is open). Where no decoder is built in,
 * such a movie doesn't open and the game goes on without it. Every other selector is logged once,
 * with its arguments, and answers 0. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "evn.h"
#include "gthread.h"
#include "gwin.h"
#include "k32.h"
#include "movie.h"
#include "music.h"
#include "plat.h"
#include "thunk.h"
#include "vfile.h"
#include "vfs.h"

#define noErr 0
#define fnfErr (-43)
#define gestaltUndefSelectorErr (-5551)
#define FOURCC(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

/* --- movies: files by refnum, sound-only movies as music.c's tracks ------------------------------ */
#define MOVIE_TAG 0x4D560000u /* a Movie is MOVIE_TAG | music.c's id; the game never looks inside */
#define MAX_FILES 8
static char g_files[MAX_FILES][1024]; /* host paths, by refnum - 1 */
static float g_movie_vol[8];

static int is_sound(const char* p)
{
    static const char* const EXT[] = { ".mp3", ".m4a", ".aif", ".aiff", ".wav" };
    size_t n = strlen(p);
    for (unsigned i = 0; i < sizeof EXT / sizeof *EXT; ++i)
    {
        size_t e = strlen(EXT[i]);
        if (n > e && !strcasecmp(p + n - e, EXT[i]))
            return 1;
    }
    return 0;
}

/* an FSSpec's name (Str255 at +6, after vRefNum and parID: QTML's, a Windows path) on the host */
static int spec_host(uint32_t spec, char* host, size_t n)
{
    char path[260];
    uint32_t len = rd8(spec + 6);
    memcpy(path, GUEST_PTR(spec + 7), len);
    path[len] = 0;
    PlatStat st;
    return vfs_host_path(path, host, n) && vf_stat(host, &st) && !st.is_dir;
}

static int movie_id(uint32_t m) { return (m & 0xFFFF0000u) == MOVIE_TAG ? (int)(m & 0xFFFF) : 0; }

/* --- movies with pictures ---------------------------------------------------------------------- */
#define VIDEO_TAG 0x4D570000u /* a Movie with pictures: VIDEO_TAG | index */
#define TB_TAG 0x54420000u    /* its TimeBase */
#define TRACK_TAG 0x54520000u /* its picture track */
#define MAX_VIDEO 4
#define MAX_GW 8

/* a GWorld: pixels in guest memory, its bounds the coordinates of the pixel at base */
typedef struct
{
    uint32_t gw, base, fmt;
    int32_t row;
    int16_t t, l, b, r;
    int owned;
} GWorld;
static GWorld g_gw[MAX_GW];

typedef struct
{
    int used;
    MovieDec* dec;
    int w, h;
    double secs;
    int16_t box[4];           /* top, left, bottom, right */
    uint32_t gworld, proc, refcon;
    double rate, t0;          /* playing at rate: movie time t0 at game time ns0 */
    uint64_t ns0;
    uint32_t tb_flags, hints; /* loopTimeBase (1), hintsLoop (2) */
} VMovie;
static VMovie g_vm[MAX_VIDEO];

static VMovie* vmovie(uint32_t h)
{
    uint32_t i = h & 0xFFFF, tag = h & 0xFFFF0000u;
    if (tag != VIDEO_TAG && tag != TB_TAG && tag != TRACK_TAG)
        return NULL;
    return i < MAX_VIDEO && g_vm[i].used ? &g_vm[i] : NULL;
}

static GWorld* gworld(uint32_t gw)
{
    for (int i = 0; i < MAX_GW; ++i)
        if (g_gw[i].gw && g_gw[i].gw == gw)
            return &g_gw[i];
    return NULL;
}

static int loops(const VMovie* m) { return (m->tb_flags & 1) || (m->hints & 2); }

static double vm_now(const VMovie* m)
{
    double t = m->t0;
    if (m->rate != 0.0)
        t += (double)(k32_game_ns() - m->ns0) / 1e9 * m->rate;
    return t < 0 ? 0 : t;
}

static void vm_set(VMovie* m, double t, double rate)
{
    m->t0 = t, m->rate = rate, m->ns0 = k32_game_ns();
}

/* the frame into the movie's GWorld, scaled to its box and cut to the GWorld's bounds */
static void vm_draw(const VMovie* m, const uint32_t* px)
{
    GWorld* g = gworld(m->gworld);
    int bt = m->box[0], bl = m->box[1], bh = m->box[2] - bt, bw = m->box[3] - bl;
    if (!g || !g->base || bw <= 0 || bh <= 0)
        return;
    int bpp = g->fmt == 32 || g->fmt == FOURCC('B', 'G', 'R', 'A') ? 4 : 2;
    int is565 = g->fmt == FOURCC('L', '5', '6', '5') || g->fmt == FOURCC('B', '5', '6', '5');
    int y0 = bt > g->t ? bt : g->t, y1 = bt + bh < g->b ? bt + bh : g->b;
    int x0 = bl > g->l ? bl : g->l, x1 = bl + bw < g->r ? bl + bw : g->r;
    for (int y = y0; y < y1; ++y)
    {
        const uint32_t* src = px + (size_t)(((2 * (y - bt) + 1) * m->h) / (2 * bh)) * (size_t)m->w;
        unsigned char* row = GUEST_PTR(g->base + (uint32_t)((y - g->t) * g->row));
        for (int x = x0; x < x1; ++x)
        {
            uint32_t c = src[((2 * (x - bl) + 1) * m->w) / (2 * bw)];
            unsigned char* o = row + (size_t)(x - g->l) * (size_t)bpp;
            if (bpp == 4)
                memcpy(o, &c, 4);
            else
            {
                uint32_t r = (c >> 16) & 0xFF, gg = (c >> 8) & 0xFF, b = c & 0xFF;
                uint16_t v = is565 ? (uint16_t)(((r >> 3) << 11) | ((gg >> 2) << 5) | (b >> 3))
                                   : (uint16_t)(((r >> 3) << 10) | ((gg >> 3) << 5) | (b >> 3));
                memcpy(o, &v, 2);
            }
        }
    }
}

/* MoviesTask for one movie: the frame due now, drawn when it changed, then the track's proc */
static void vm_task(VMovie* m)
{
    double t = vm_now(m);
    if (m->secs > 0 && t >= m->secs)
    {
        if (loops(m) && m->rate != 0.0)
        {
            t = fmod(t, m->secs);
            vm_set(m, t, m->rate);
        }
        else
            t = m->secs;
    }
    const uint32_t* px = NULL;
    if (!moviedec_frame(m->dec, t, &px) || !px)
        return;
    vm_draw(m, px);
    if (m->proc)
    {
        uint32_t a[2] = { TRACK_TAG | (uint32_t)(m - g_vm), m->refcon };
        guest_call(m->proc, 2, a);
    }
}

static void vm_close(VMovie* m)
{
    moviedec_close(m->dec);
    memset(m, 0, sizeof *m);
}

/* the one Component this QuickTime has: the Animation decompressor the game asks for */
#define FAKE_COMPONENT 0x51540001u

static const char* sel_name(uint32_t sel)
{
    switch (sel)
    {
    case 0x010004: return "FindNextComponent";
    case 0x110001: return "Gestalt";
    case 0x1d0008: return "InitializeQTML";
    case 0x1d0009: return "TerminateQTML";
    case 0x020001: return "EnterMovies";
    case 0x020002: return "ExitMovies";
    case 0x020005: return "MoviesTask";
    case 0x02000b: return "StartMovie";
    case 0x02000c: return "StopMovie";
    case 0x02000d: return "GoToBeginningOfMovie";
    case 0x020016: return "SetMovieGWorld";
    case 0x020023: return "DisposeMovie";
    case 0x0200d5: return "CloseMovieFile";
    case 0x0200dd: return "IsMovieDone";
    case 0x0200f0: return "NewMovieFromFile";
    case 0x0f00e2: return "FSMakeFSSpec";
    case 0x150006: return "MemError";
    case 0x15003e: return "BlockMove";
    case 0x180008: return "GetDateTime";
    case 0x180024: return "Microseconds";
    case 0x1d0022: return "DebugStr";
    case 0x1e006d: return "Random";
    case 0x1e00b4: return "NewRgn";
    case 0x280025: return "StringToNum";
    case 0x0200f9: return "GetMovieBox";
    case 0x0200fa: return "SetMovieBox";
    case 0x020192: return "OpenMovieFile";
    case 0x02002e: return "GetMovieVolume";
    case 0x02002f: return "SetMovieVolume";
    case 0x020007: return "PrerollMovie";
    case 0x020012: return "GetMovieTimeBase";
    case 0x02002b: return "GetMoviePreferredRate";
    case 0x02002d: return "SetMovieRate";
    case 0x02009d: return "SetTrackGWorld";
    case 0x0200b1: return "GetTimeBaseFlags";
    case 0x0200b2: return "SetTimeBaseFlags";
    case 0x0201a1: return "SetMoviePlayHints";
    case 0x020208: return "GetMovieIndTrackType";
    case 0x03008b: return "NewGWorldFromPtr";
    case 0x1c0005: return "DisposeGWorld";
    default: return NULL;
    }
}

/* each unknown selector once: its arguments, to name it from the call sites */
static void log_call(Guest* g, uint32_t sel, const char* note)
{
    static uint32_t seen[128];
    static unsigned n;
    for (unsigned i = 0; i < n; ++i)
        if (seen[i] == sel)
            return;
    if (n < 128)
        seen[n++] = sel;
    const char* name = sel_name(sel);
    rt_log("[qt] %06x %s from %08x (%08x %08x %08x %08x)%s\n", sel, name ? name : "?", rd32(g->esp), ARG(0), ARG(1),
        ARG(2), ARG(3), note);
}

/* QuickDraw's randSeed: Park-Miller, as the Toolbox's Random */
static uint32_t g_rand_seed = 1;

/* EVN_SEED=<n> (a test run that repeats): the clock starts at the same moment each run (n seconds
 * into 2026, and on with the game's own clock), and QuickDraw's Random starts from n. The game seeds
 * its random numbers from GetDateTime, so where the ship starts and what it meets repeat too. */
static int g_seeded;
static uint32_t g_seed;

/* seconds since 1904-01-01, local time, as the Mac counts */
static uint32_t mac_now(void)
{
    if (g_seeded)
        return 3850329600u + g_seed + (uint32_t)(k32_game_ns() / 1000000000u); /* 2026-01-01 */
    /* local = UTC - bias (plat.h), which is tm_gmtoff on POSIX and the time zone's bias on Windows */
    int64_t t = (int64_t)(plat_wall_ms() / 1000u);
    return (uint32_t)(t - (int64_t)plat_utc_bias_minutes() * 60 + 2082844800LL);
}

/* a Mac handle (a pointer to a master pointer) to n zeroed bytes of guest memory */
static uint32_t new_handle(uint32_t n)
{
    uint32_t h = gheap_alloc(4, 1), p = gheap_alloc(n ? n : 1, 1);
    wr32(h, p);
    return h;
}

/* the Movie Toolbox calls for a movie with pictures (and the GWorlds it draws into); 1 if handled */
static int video_call(Guest* g, uint32_t sel)
{
    VMovie* m = vmovie(ARG(0));
    switch (sel)
    {
    case 0x03008b: /* NewGWorldFromPtr(GWorldPtr*, pixelFormat, Rect* bounds, CTab, GDevice, flags, Ptr, rowBytes) */
    {
        GWorld* w = NULL;
        for (int i = 0; i < MAX_GW && !w; ++i)
            if (!g_gw[i].gw)
                w = &g_gw[i];
        uint32_t r = ARG(2);
        if (!w || !ARG(0) || !r)
        {
            g->eax = (uint32_t)(int32_t)-108; /* memFullErr */
            g->esp += 4u;
            return 1;
        }
        memset(w, 0, sizeof *w);
        w->fmt = ARG(1);
        w->t = (int16_t)rd16(r), w->l = (int16_t)rd16(r + 2), w->b = (int16_t)rd16(r + 4), w->r = (int16_t)rd16(r + 6);
        w->base = ARG(6), w->row = (int32_t)ARG(7);
        int bpp = w->fmt == 32 || w->fmt == FOURCC('B', 'G', 'R', 'A') ? 4 : 2;
        if (!w->base) /* NewGWorld: pixels of its own */
        {
            w->row = ((w->r - w->l) * bpp + 3) & ~3;
            w->base = gheap_alloc((uint32_t)(w->row * (w->b - w->t) + 4), 1);
            w->owned = 1;
        }
        w->gw = gheap_alloc(0x100, 1); /* a port: the game only hands it back */
        wr32(ARG(0), w->gw);
        rt_log("[qt] NewGWorldFromPtr format %08x, bounds %d,%d - %d,%d, pixels %08x, row %d -> %08x\n", w->fmt,
            w->l, w->t, w->r, w->b, w->base, w->row, w->gw);
        g->eax = noErr;
        g->esp += 4u;
        return 1;
    }
    case 0x1c0005: /* DisposeGWorld(GWorldPtr) */
    {
        GWorld* w = gworld(ARG(0));
        if (w)
        {
            if (w->owned)
                gheap_free(w->base);
            gheap_free(w->gw);
            memset(w, 0, sizeof *w);
        }
        g->eax = 0;
        g->esp += 4u;
        return 1;
    }
    default:
        break;
    }
    if (!m)
        return 0;
    uint32_t ret = 0;
    switch (sel)
    {
    case 0x020016: /* SetMovieGWorld(Movie, CGrafPtr, GDHandle) */
        m->gworld = ARG(1);
        break;
    case 0x02009d: /* SetTrackGWorld(Track, CGrafPtr, GDHandle, TrackTransferUPP, refCon) */
        m->gworld = ARG(1), m->proc = ARG(3), m->refcon = ARG(4);
        break;
    case 0x0200f9: /* GetMovieBox(Movie, Rect*) */
        for (int i = 0; i < 4; ++i)
            wr16(ARG(1) + 2u * (uint32_t)i, (uint16_t)m->box[i]);
        break;
    case 0x0200fa: /* SetMovieBox(Movie, const Rect*) */
        for (int i = 0; i < 4; ++i)
            m->box[i] = (int16_t)rd16(ARG(1) + 2u * (uint32_t)i);
        break;
    case 0x020208: /* GetMovieIndTrackType(Movie, index, trackType, flags): its one picture track */
        ret = ARG(1) == 1 && ARG(2) == FOURCC('v', 'i', 'd', 'e') ? TRACK_TAG | (ARG(0) & 0xFFFF) : 0;
        break;
    case 0x020012: /* GetMovieTimeBase(Movie) */
        ret = TB_TAG | (ARG(0) & 0xFFFF);
        break;
    case 0x0200b1: /* GetTimeBaseFlags(TimeBase) */
        ret = m->tb_flags;
        break;
    case 0x0200b2: /* SetTimeBaseFlags(TimeBase, flags): loopTimeBase 1 */
        m->tb_flags = ARG(1);
        break;
    case 0x0201a1: /* SetMoviePlayHints(Movie, flags, mask): hintsLoop 2 */
        m->hints = (m->hints & ~ARG(2)) | (ARG(1) & ARG(2));
        break;
    case 0x02002b: /* GetMoviePreferredRate(Movie): 1.0 */
        ret = 0x10000;
        break;
    case 0x020007: /* PrerollMovie(Movie, time, rate) */
        break;
    case 0x02002d: /* SetMovieRate(Movie, Fixed) */
        vm_set(m, vm_now(m), (double)(int32_t)ARG(1) / 65536.0);
        break;
    case 0x02000b: /* StartMovie */
        vm_set(m, vm_now(m), m->rate != 0.0 ? m->rate : 1.0);
        break;
    case 0x02000c: /* StopMovie */
        vm_set(m, vm_now(m), 0.0);
        break;
    case 0x02000d: /* GoToBeginningOfMovie */
        vm_set(m, 0.0, m->rate);
        break;
    case 0x0200dd: /* IsMovieDone */
        ret = !loops(m) && vm_now(m) >= m->secs;
        break;
    case 0x020005: /* MoviesTask(Movie, ms) */
        vm_task(m);
        break;
    case 0x02002e: /* GetMovieVolume: no sound of its own */
        ret = 0x100;
        break;
    case 0x02002f: /* SetMovieVolume */
        break;
    case 0x020023: /* DisposeMovie */
        log_call(g, sel, "");
        vm_close(m);
        break;
    default:
        return 0;
    }
    g->eax = ret;
    g->esp += 4u;
    return 1;
}

static void sh_theQuickTimeDispatcher(Guest* g)
{
    uint32_t sel = g->eax;
    if (video_call(g, sel))
        return;
    if (sel == 0x020005 && !ARG(0)) /* MoviesTask(NULL): every movie */
        for (int i = 0; i < MAX_VIDEO; ++i)
            if (g_vm[i].used)
                vm_task(&g_vm[i]);
    switch (sel)
    {
    case 0x180008: /* GetDateTime(unsigned long* secs) */
        if (ARG(0))
            wr32(ARG(0), mac_now());
        RETC(noErr);
    case 0x180024: /* Microseconds(UnsignedWide*): { lo, hi } */
    {
        uint64_t us = k32_game_ns() / 1000u;
        wr32(ARG(0), (uint32_t)us), wr32(ARG(0) + 4, (uint32_t)(us >> 32));
        RETC(0);
    }
    case 0x1e006d: /* Random(): -32767 .. 32767 */
    {
        g_rand_seed = (uint32_t)(((uint64_t)g_rand_seed * 16807u) % 0x7FFFFFFFu);
        uint32_t r = g_rand_seed & 0xFFFF;
        RETC(r == 0x8000 ? 0 : (uint32_t)(int32_t)(int16_t)r);
    }
    case 0x1e00b4: /* NewRgn(): an empty region { rgnSize 10, rgnBBox 0 } */
    {
        uint32_t h = new_handle(10);
        wr16(rd32(h), 10);
        RETC(h);
    }
    case 0x15003e: /* BlockMove(src, dst, n) */
        if (ARG(2))
            memmove(GUEST_PTR(ARG(1)), GUEST_PTR(ARG(0)), ARG(2));
        RETC(0);
    case 0x150006: /* MemError() */
        RETC(noErr);
    case 0x280025: /* StringToNum(Str255, long*) */
    {
        uint32_t p = ARG(0);
        int n = rd8(p), i = 1, neg = 0;
        int32_t v = 0;
        if (i <= n && (rd8(p + 1) == '-' || rd8(p + 1) == '+'))
            neg = rd8(p + 1) == '-', ++i;
        for (; i <= n; ++i)
            v = v * 10 + (int32_t)(rd8(p + (uint32_t)i) - '0');
        wr32(ARG(1), (uint32_t)(neg ? -v : v));
        RETC(0);
    }
    case 0x1d0022: /* DebugStr(Str255) */
    {
        char m[256];
        uint32_t n = rd8(ARG(0));
        memcpy(m, GUEST_PTR(ARG(0) + 1), n);
        m[n] = 0;
        for (uint32_t i = 0; i < n; ++i)
            if (m[i] == '\r')
                m[i] = ' ';
        rt_log("[qt] DebugStr from %08x: %s\n", rd32(g->esp), m);
        RETC(0);
    }
    case 0x110001: /* Gestalt(selector, long* response) */
        if (ARG(0) == FOURCC('q', 't', 'i', 'm'))
        {
            wr32(ARG(1), 0x07408000u); /* 7.4.8 */
            log_call(g, sel, " -> 7.4.8");
            RETC(noErr);
        }
        log_call(g, sel, " -> undefined");
        RETC((uint32_t)gestaltUndefSelectorErr);
    case 0x010004: /* FindNextComponent(Component, ComponentDescription*) */
        log_call(g, sel, "");
        RETC(ARG(0) ? 0 : FAKE_COMPONENT);
    case 0x1d0008: /* InitializeQTML(flags) */
    case 0x020001: /* EnterMovies */
    case 0x020002: /* ExitMovies */
        log_call(g, sel, "");
        RETC(noErr);
    case 0x1d0009: /* TerminateQTML */
        RETC(0);
    case 0x0f00e2: /* FSMakeFSSpec(vRefNum, dirID, Str255 name, FSSpec*) */
    {
        uint32_t name = ARG(2), spec = ARG(3), n = rd8(name);
        wr16(spec, 0), wr32(spec + 2, 0), wr8(spec + 6, (uint8_t)n);
        memmove(GUEST_PTR(spec + 7), GUEST_PTR(name + 1), n);
        char host[1024];
        int ok = spec_host(spec, host, sizeof host);
        char m[300];
        snprintf(m, sizeof m, " \"%.*s\" -> %s", (int)n, (const char*)GUEST_PTR(name + 1), ok ? "found" : "fnfErr");
        log_call(g, sel, m);
        RETC(ok ? noErr : (uint32_t)(int32_t)fnfErr);
    }
    case 0x020192: /* OpenMovieFile(FSSpec*, short* refnum, perm) */
    {
        char host[1024];
        if (!spec_host(ARG(0), host, sizeof host))
        {
            log_call(g, sel, " -> fnfErr");
            RETC((uint32_t)(int32_t)fnfErr);
        }
        int r = 0;
        while (r < MAX_FILES && g_files[r][0])
            ++r;
        if (r == MAX_FILES)
            RETC((uint32_t)(int32_t)fnfErr);
        snprintf(g_files[r], sizeof g_files[r], "%s", host);
        if (ARG(1))
            wr16(ARG(1), (uint16_t)(r + 1));
        rt_log("[qt] OpenMovieFile %s: refnum %d\n", host, r + 1);
        RETC(noErr);
    }
    case 0x0200d5: /* CloseMovieFile(refnum) */
    {
        int r = (int)(int16_t)ARG(0);
        if (r >= 1 && r <= MAX_FILES)
            g_files[r - 1][0] = 0;
        RETC(noErr);
    }
    case 0x0200f0: /* NewMovieFromFile(Movie*, refnum, short* resId, StringPtr, flags, Boolean* changed) */
    {
        int r = (int)(int16_t)ARG(1);
        const char* file = r >= 1 && r <= MAX_FILES && g_files[r - 1][0] ? g_files[r - 1] : NULL;
        if (file && !is_sound(file)) /* pictures */
        {
            int i = 0;
            while (i < MAX_VIDEO && g_vm[i].used)
                ++i;
            VMovie* m = i < MAX_VIDEO ? &g_vm[i] : NULL;
            if (m && (m->dec = moviedec_open(file, &m->w, &m->h, &m->secs)) != NULL)
            {
                m->used = 1;
                m->box[0] = 0, m->box[1] = 0, m->box[2] = (int16_t)m->h, m->box[3] = (int16_t)m->w;
                wr32(ARG(0), VIDEO_TAG | (uint32_t)i);
                if (ARG(5))
                    wr8(ARG(5), 0);
                rt_log("[qt] NewMovieFromFile %s: %d x %d, %.2f s\n", file, m->w, m->h, m->secs);
                RETC(noErr);
            }
            rt_log("[qt] NewMovieFromFile %s: not played\n", file);
            RETC((uint32_t)(int32_t)fnfErr);
        }
        int id = file ? music_open(file) : 0;
        log_call(g, sel, id ? " -> music" : " -> fnfErr");
        if (!id)
            RETC((uint32_t)(int32_t)fnfErr);
        wr32(ARG(0), MOVIE_TAG | (uint32_t)id);
        if (ARG(5))
            wr8(ARG(5), 0);
        g_movie_vol[id & 7] = 1.0f;
        RETC(noErr);
    }
    case 0x02000b: /* StartMovie(Movie) */
        log_call(g, sel, "");
        music_start(movie_id(ARG(0)));
        RETC(0);
    case 0x02000c: /* StopMovie(Movie) */
        music_stop(movie_id(ARG(0)));
        RETC(0);
    case 0x02000d: /* GoToBeginningOfMovie(Movie) */
        music_rewind(movie_id(ARG(0)));
        RETC(0);
    case 0x0200dd: /* IsMovieDone(Movie): Boolean */
        RETC(movie_id(ARG(0)) ? (uint32_t)music_done(movie_id(ARG(0))) : 1u);
    case 0x020005: /* MoviesTask(Movie, maxMilliSecs): the audio thread plays it */
        RETC(0);
    case 0x020023: /* DisposeMovie(Movie) */
        log_call(g, sel, "");
        music_close(movie_id(ARG(0)));
        RETC(0);
    case 0x02002e: /* GetMovieVolume(Movie): 8.8 fixed, 0x100 full */
        RETC((uint32_t)(int32_t)(int16_t)(g_movie_vol[movie_id(ARG(0)) & 7] * 256.0f));
    case 0x02002f: /* SetMovieVolume(Movie, short 8.8): the game's music volume */
    {
        float v = (float)(int16_t)ARG(1) / 256.0f;
        log_call(g, sel, "");
        g_movie_vol[movie_id(ARG(0)) & 7] = v;
        music_volume(movie_id(ARG(0)), v);
        RETC(0);
    }
    default:
        log_call(g, sel, " -> 0");
        RETC(0);
    }
}

/* the other two exports the glue looks up: component calls (not seen yet) */
static void sh__CallComponent(Guest* g)
{
    rt_log("[qt] _CallComponent from %08x (%08x %08x %08x)\n", rd32(g->esp), ARG(0), ARG(1), ARG(2));
    RETC(0);
}

static void sh__CallComponentFunctionWithStorage(Guest* g)
{
    rt_log("[qt] _CallComponentFunctionWithStorage from %08x (%08x %08x %08x)\n", rd32(g->esp), ARG(0), ARG(1), ARG(2));
    RETC(0);
}

static const ShimDef QUICKTIME[] = {
    { "quicktime.qts", "theQuickTimeDispatcher", sh_theQuickTimeDispatcher },
    { "quicktime.qts", "_CallComponent", sh__CallComponent },
    { "quicktime.qts", "_CallComponentFunctionWithStorage", sh__CallComponentFunctionWithStorage },
    { NULL, NULL, NULL },
};

void quicktime_init(void)
{
    const char* seed = getenv("EVN_SEED");
    if (seed && *seed)
        g_seeded = 1, g_seed = (uint32_t)strtoul(seed, NULL, 10);
    g_rand_seed = (g_seeded ? g_seed : mac_now() ^ (uint32_t)rt_monotonic_ns()) & 0x7FFFFFFFu;
    if (!g_rand_seed)
        g_rand_seed = 1;
    thunk_register(QUICKTIME);
}
