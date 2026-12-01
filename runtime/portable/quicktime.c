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
 * Beyond that: QuickTime 7.4 for Gestalt, the Animation codec found, the Movie Toolbox entered, and
 * movie files that do not open (so no music or movies yet: M3). Every other selector is logged
 * once, with its arguments, and answers 0. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "evn.h"
#include "gthread.h"
#include "gwin.h"
#include "thunk.h"

#define noErr 0
#define fnfErr (-43)
#define gestaltUndefSelectorErr (-5551)
#define FOURCC(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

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

/* seconds since 1904-01-01, local time, as the Mac counts */
static uint32_t mac_now(void)
{
    time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    return (uint32_t)((int64_t)t + lt.tm_gmtoff + 2082844800LL);
}

/* a Mac handle (a pointer to a master pointer) to n zeroed bytes of guest memory */
static uint32_t new_handle(uint32_t n)
{
    uint32_t h = gheap_alloc(4, 1), p = gheap_alloc(n ? n : 1, 1);
    wr32(h, p);
    return h;
}

static void sh_theQuickTimeDispatcher(Guest* g)
{
    uint32_t sel = g->eax;
    switch (sel)
    {
    case 0x180008: /* GetDateTime(unsigned long* secs) */
        if (ARG(0))
            wr32(ARG(0), mac_now());
        RETC(noErr);
    case 0x180024: /* Microseconds(UnsignedWide*): { lo, hi } */
    {
        uint64_t us = rt_monotonic_ns() / 1000u;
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
    case 0x020192: /* OpenMovieFile(FSSpec*, short* refnum, perm) */
    case 0x0200f0: /* NewMovieFromFile(Movie*, refnum, ...) */
        log_call(g, sel, " -> fnfErr (no movies yet)");
        RETC((uint32_t)(int32_t)fnfErr);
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
    g_rand_seed = (mac_now() ^ (uint32_t)rt_monotonic_ns()) & 0x7FFFFFFFu;
    if (!g_rand_seed)
        g_rand_seed = 1;
    thunk_register(QUICKTIME);
}
