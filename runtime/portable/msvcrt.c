/* msvcrt.dll: the C library EV Nova Community Edition's own code imports. CE is built with MinGW
 * against the system msvcrt, so its start-up (crt2's __tmainCRTStartup), its strings and its
 * printf calls come here. (The original game's code has its own C library, statically linked and
 * translated with the rest.)
 *
 * Every function here is cdecl: the caller pops the arguments (RETC). Guest memory is reached
 * through the guest window; strings are code page 1252, as the guest sees them.
 *
 * Imported data (_iob, __initenv) is not called but read: msvcrt_bind() points those import slots
 * at guest memory once the image is mapped. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gthread.h"
#include "gwin.h"
#include "k32.h"
#include "kobj.h"
#include "pe.h"
#include "thunk.h"

/* --- formatting with guest arguments ---------------------------------------------------------- */

/* printf's formatting into a host buffer: fmt and its arguments in guest memory, args the guest
 * address of the first (each int-sized one 4 bytes, double and 64-bit ones 8, as on 32-bit x86).
 * Returns the length the whole result has, as C99's vsnprintf does (out holds at most n - 1 of it). */
size_t msvcrt_format(char* out, size_t n, uint32_t fmt, uint32_t args)
{
    size_t len = 0;
    char tmp[512];
#define PUT(s, k)                                                       \
    do                                                                  \
    {                                                                   \
        size_t k_ = (k);                                                \
        if (len < n)                                                    \
            memcpy(out + len, (s), len + k_ < n ? k_ : n - len);        \
        len += k_;                                                      \
    } while (0)
    for (uint32_t p = fmt;;)
    {
        char c = (char)rd8(p++);
        if (!c)
            break;
        if (c != '%')
        {
            PUT(&c, 1);
            continue;
        }
        /* %[flags][width][.precision][length]conversion, rebuilt for the host's snprintf */
        char spec[32];
        size_t sl = 0;
        spec[sl++] = '%';
        while (strchr("-+ #0", (char)rd8(p)) && sl < 8)
            spec[sl++] = (char)rd8(p++);
        if (rd8(p) == '*')
        {
            p++;
            sl += (size_t)snprintf(spec + sl, sizeof spec - sl, "%d", (int32_t)rd32(args));
            args += 4;
        }
        else
            while (isdigit(rd8(p)) && sl < 16)
                spec[sl++] = (char)rd8(p++);
        if (rd8(p) == '.')
        {
            spec[sl++] = (char)rd8(p++);
            if (rd8(p) == '*')
            {
                p++;
                sl += (size_t)snprintf(spec + sl, sizeof spec - sl, "%d", (int32_t)rd32(args));
                args += 4;
            }
            else
                while (isdigit(rd8(p)) && sl < 24)
                    spec[sl++] = (char)rd8(p++);
        }
        int wide64 = 0, half = 0, wide_str = 0;
        for (;;)
        {
            char m = (char)rd8(p);
            if (m == 'l' && rd8(p + 1) == 'l')
                wide64 = 1, p += 2;
            else if (m == 'I' && rd8(p + 1) == '6' && rd8(p + 2) == '4')
                wide64 = 1, p += 3;
            else if (m == 'I' && rd8(p + 1) == '3' && rd8(p + 2) == '2')
                p += 3;
            else if (m == 'l' || m == 'w')
                wide_str = 1, p++;
            else if (m == 'h')
                half = 1, p++;
            else if (m == 'L' || m == 'z' || m == 't' || m == 'j')
                p++;
            else
                break;
        }
        char conv = (char)rd8(p++);
        int k = 0;
        switch (conv)
        {
        case 'd':
        case 'i':
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            if (wide64)
            {
                spec[sl++] = 'l', spec[sl++] = 'l', spec[sl++] = conv, spec[sl] = 0;
                uint64_t v = rd64(args);
                args += 8;
                k = (conv == 'd' || conv == 'i') ? snprintf(tmp, sizeof tmp, spec, (long long)v)
                                                 : snprintf(tmp, sizeof tmp, spec, (unsigned long long)v);
            }
            else
            {
                spec[sl++] = conv, spec[sl] = 0;
                uint32_t v = rd32(args);
                args += 4;
                if (half)
                    v = (conv == 'd' || conv == 'i') ? (uint32_t)(int32_t)(int16_t)v : (v & 0xFFFFu);
                k = (conv == 'd' || conv == 'i') ? snprintf(tmp, sizeof tmp, spec, (int)(int32_t)v)
                                                 : snprintf(tmp, sizeof tmp, spec, (unsigned)v);
            }
            break;
        case 'c':
        case 'C':
            spec[sl++] = 'c', spec[sl] = 0;
            k = snprintf(tmp, sizeof tmp, spec, (int)(rd32(args) & 0xFF));
            args += 4;
            break;
        case 'p':
            k = snprintf(tmp, sizeof tmp, "%08X", rd32(args));
            args += 4;
            break;
        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G':
        case 'a':
        case 'A':
        {
            spec[sl++] = conv, spec[sl] = 0;
            double v;
            uint64_t bits = rd64(args);
            memcpy(&v, &bits, 8);
            args += 8;
            k = snprintf(tmp, sizeof tmp, spec, v);
            break;
        }
        case 's':
        case 'S':
        {
            uint32_t s = rd32(args);
            args += 4;
            /* %s is narrow, %ls / %ws / %S wide (in a narrow printf) */
            const char* str = "(null)";
            char* conv_buf = NULL;
            if (s && (wide_str || conv == 'S'))
            {
                size_t wl = 0;
                while (rd16(s + 2 * (uint32_t)wl))
                    wl++;
                conv_buf = (char*)malloc(wl + 1);
                for (size_t i = 0; i < wl; ++i)
                {
                    uint16_t w = rd16(s + 2 * (uint32_t)i);
                    conv_buf[i] = (char)(w < 256 ? w : '?');
                }
                conv_buf[wl] = 0;
                str = conv_buf;
            }
            else if (s)
                str = (const char*)GUEST_PTR(s);
            spec[sl++] = 's', spec[sl] = 0;
            int need = snprintf(NULL, 0, spec, str);
            char* big = (char*)malloc((size_t)need + 1);
            snprintf(big, (size_t)need + 1, spec, str);
            PUT(big, (size_t)need);
            free(big);
            free(conv_buf);
            continue;
        }
        case 'n':
            args += 4; /* writing the count back is not supported (and not used) */
            continue;
        case '%':
            PUT("%", 1);
            continue;
        default:
            /* unknown: printed as is */
            PUT("%", 1);
            if (conv)
                PUT(&conv, 1);
            else
                p--;
            continue;
        }
        if (k > 0)
            PUT(tmp, (size_t)k < sizeof tmp ? (size_t)k : sizeof tmp - 1);
    }
    if (n)
        out[len < n ? len : n - 1] = 0;
#undef PUT
    return len;
}

/* The whole formatted string, malloc'd. */
static char* format_all(uint32_t fmt, uint32_t args)
{
    char small[256];
    size_t need = msvcrt_format(small, sizeof small, fmt, args);
    char* s = (char*)malloc(need + 1);
    if (need < sizeof small)
        memcpy(s, small, need + 1);
    else
        msvcrt_format(s, need + 1, fmt, args);
    return s;
}

/* --- the guest's FILE objects: stdin, stdout and stderr only (_iob[0..2], 32 bytes each) ------- */
static uint32_t g_iob;

/* Host stream for a guest FILE*: stdout/stderr, or NULL for anything else. */
static FILE* host_stream(uint32_t f)
{
    if (f == g_iob + 32)
        return stdout;
    if (f == g_iob + 64)
        return stderr;
    return NULL;
}

static int write_stream(uint32_t f, const void* data, size_t n)
{
    FILE* h = host_stream(f);
    if (!h)
        return -1;
    fwrite(data, 1, n, h);
    return (int)n;
}

/* --- start-up and exit ------------------------------------------------------------------------ */
static uint32_t g_fmode, g_commode, g_acmdln, g_argv, g_envp, g_initenv, g_errno;
static uint32_t g_onexit[64];
static unsigned g_nonexit;

static void sh___set_app_type(Guest* g) { RETC(0); }
static void sh___setusermatherr(Guest* g) { RETC(0); }
static void sh___p__fmode(Guest* g) { RETC(g_fmode); }
static void sh___p__commode(Guest* g) { RETC(g_commode); }
static void sh___p__acmdln(Guest* g) { RETC(g_acmdln); }
static void sh__errno(Guest* g) { RETC(g_errno); }

/* __getmainargs(&argc, &argv, &envp, dowildcard, &startupinfo) */
static void sh___getmainargs(Guest* g)
{
    wr32(ARG(0), 1);
    wr32(ARG(1), g_argv);
    wr32(ARG(2), g_envp);
    RETC(0);
}

/* _initterm(begin, end): calls every non-NULL function pointer in [begin, end) */
static void sh__initterm(Guest* g)
{
    uint32_t b = ARG(0), e = ARG(1);
    for (uint32_t p = b; p < e; p += 4)
    {
        uint32_t fn = rd32(p);
        if (fn)
            guest_call(fn, 0, NULL);
    }
    RETC(0);
}

static void sh__onexit(Guest* g)
{
    uint32_t fn = ARG(0);
    if (g_nonexit >= sizeof g_onexit / sizeof g_onexit[0])
        RETC(0);
    g_onexit[g_nonexit++] = fn;
    RETC(fn);
}

static void run_onexit(void)
{
    while (g_nonexit)
    {
        uint32_t fn = g_onexit[--g_nonexit];
        if (fn)
            guest_call(fn, 0, NULL);
    }
}

static void sh__cexit(Guest* g)
{
    run_onexit();
    RETC(0);
}

static void sh_exit(Guest* g)
{
    uint32_t code = ARG(0);
    run_onexit();
    rt_log("[recomp] exit(%u)\n", code);
    fflush(stdout);
    exit((int)code);
}

static void sh_abort(Guest* g)
{
    rt_fatal(g, rd32(g->esp), "abort() called");
}

static void sh__amsg_exit(Guest* g)
{
    char what[64];
    snprintf(what, sizeof what, "_amsg_exit(%u): the C library gave up", ARG(0));
    rt_fatal(g, rd32(g->esp), what);
}

/* signal(sig, handler): accepted and never raised; the previous handler was SIG_DFL (0) */
static void sh_signal(Guest* g) { RETC(0); }

static void sh_getenv(Guest* g)
{
    /* the guest's environment is empty (GetEnvironmentStrings agrees) */
    RETC(0);
}

/* --- threads ----------------------------------------------------------------------------------- */
/* _beginthreadex(security, stack, start, arg, flags, &tid): CreateThread's arguments, cdecl */
static void sh__beginthreadex(Guest* g)
{
    uint32_t tid = 0;
    uint32_t h = k_thread_create(ARG(2), ARG(3), (ARG(4) & 4) != 0 /* CREATE_SUSPENDED */, &tid);
    if (ARG(5))
        wr32(ARG(5), tid);
    RETC(h);
}

static void sh__endthreadex(Guest* g) { k_thread_exit(ARG(0)); }

/* --- memory ------------------------------------------------------------------------------------ */
static void sh_malloc(Guest* g) { RETC(gheap_alloc(ARG(0) ? ARG(0) : 1, 0)); }
static void sh_calloc(Guest* g)
{
    uint64_t n = (uint64_t)ARG(0) * ARG(1);
    RETC(n > 0xFFFFFFFFull ? 0 : gheap_alloc(n ? (uint32_t)n : 1, 1));
}
static void sh_free(Guest* g)
{
    if (ARG(0))
        gheap_free(ARG(0));
    RETC(0);
}
static void sh_realloc(Guest* g)
{
    uint32_t p = ARG(0), n = ARG(1);
    if (!p)
        RETC(gheap_alloc(n ? n : 1, 0));
    if (!n)
    {
        gheap_free(p);
        RETC(0);
    }
    RETC(gheap_realloc(p, n, 0, 0));
}

static void sh_memcpy(Guest* g)
{
    memmove(GUEST_PTR(ARG(0)), GUEST_PTR(ARG(1)), ARG(2));
    RETC(ARG(0));
}
static void sh_memmove(Guest* g)
{
    memmove(GUEST_PTR(ARG(0)), GUEST_PTR(ARG(1)), ARG(2));
    RETC(ARG(0));
}
static void sh_memset(Guest* g)
{
    memset(GUEST_PTR(ARG(0)), (int)(ARG(1) & 0xFF), ARG(2));
    RETC(ARG(0));
}
static void sh_memcmp(Guest* g) { RETC((uint32_t)memcmp(GUEST_PTR(ARG(0)), GUEST_PTR(ARG(1)), ARG(2))); }

/* --- strings ----------------------------------------------------------------------------------- */
static void sh_strlen(Guest* g) { RETC((uint32_t)strlen(ARGS(0))); }
static void sh_strcmp(Guest* g) { RETC((uint32_t)strcmp(ARGS(0), ARGS(1))); }
static void sh_strncmp(Guest* g) { RETC((uint32_t)strncmp(ARGS(0), ARGS(1), ARG(2))); }
static void sh__strdup(Guest* g) { RETC(ARG(0) ? gheap_strdup(ARGS(0)) : 0); }
static void sh__ismbblead(Guest* g) { RETC(0); } /* code page 1252 has no lead bytes */

static void sh_strchr(Guest* g)
{
    const char* s = ARGS(0);
    const char* r = strchr(s, (int)(ARG(1) & 0xFF));
    RETC(r ? ARG(0) + (uint32_t)(r - s) : 0);
}

static void sh_strtol(Guest* g)
{
    const char* s = ARGS(0);
    char* end;
    long v = strtol(s, &end, (int)ARG(2));
    if (ARG(1))
        wr32(ARG(1), ARG(0) + (uint32_t)(end - s));
    if (v > 0x7FFFFFFFL)
        v = 0x7FFFFFFFL;
    if (v < -0x7FFFFFFFL - 1)
        v = -0x7FFFFFFFL - 1;
    RETC((uint32_t)(int32_t)v);
}

static void sh_strtoul(Guest* g)
{
    const char* s = ARGS(0);
    char* end;
    unsigned long v = strtoul(s, &end, (int)ARG(2));
    if (ARG(1))
        wr32(ARG(1), ARG(0) + (uint32_t)(end - s));
    RETC((uint32_t)(v > 0xFFFFFFFFul ? 0xFFFFFFFFul : v));
}

/* atof: a double, returned in st(0) */
static void sh_atof(Guest* g)
{
    double v = atof(ARGS(0));
    fpush(g, v);
    RETC(g->eax);
}

/* _splitpath(path, drive, dir, fname, ext): each output optional */
static void split_path(const char* path, uint32_t drive, uint32_t dir, uint32_t fname, uint32_t ext)
{
    const char* p = path;
    if (drive)
        wr8(drive, 0);
    if (p[0] && p[1] == ':')
    {
        if (drive)
        {
            wr8(drive, (uint8_t)p[0]), wr8(drive + 1, ':'), wr8(drive + 2, 0);
        }
        p += 2;
    }
    const char* last_sep = NULL;
    for (const char* q = p; *q; ++q)
        if (*q == '\\' || *q == '/')
            last_sep = q;
    const char* name = last_sep ? last_sep + 1 : p;
    if (dir)
    {
        size_t n = (size_t)(name - p);
        memcpy(GUEST_PTR(dir), p, n);
        wr8(dir + (uint32_t)n, 0);
    }
    const char* dot = strrchr(name, '.');
    if (!dot)
        dot = name + strlen(name);
    if (fname)
    {
        size_t n = (size_t)(dot - name);
        memcpy(GUEST_PTR(fname), name, n);
        wr8(fname + (uint32_t)n, 0);
    }
    if (ext)
    {
        size_t n = strlen(dot);
        memcpy(GUEST_PTR(ext), dot, n + 1);
    }
}

static void sh__splitpath(Guest* g)
{
    char path[1024];
    snprintf(path, sizeof path, "%s", ARGS(0));
    split_path(path, ARG(1), ARG(2), ARG(3), ARG(4));
    RETC(0);
}

/* _wsplitpath(path, drive, dir, fname, ext): _splitpath's wide one (UTF-16), for CE's crash report */
static void put_wide(uint32_t to, uint32_t from, uint32_t n)
{
    if (!to)
        return;
    for (uint32_t i = 0; i < n; ++i)
        wr16(to + 2 * i, rd16(from + 2 * i));
    wr16(to + 2 * n, 0);
}

static void sh__wsplitpath(Guest* g)
{
    uint32_t p = ARG(0), len = 0;
    while (rd16(p + 2 * len))
        ++len;
    uint32_t at = 0;
    if (len >= 2 && rd16(p + 2) == ':')
        at = 2;
    put_wide(ARG(1), p, at);
    uint32_t slash = at; /* just past the last \ or / */
    for (uint32_t i = at; i < len; ++i)
        if (rd16(p + 2 * i) == '\\' || rd16(p + 2 * i) == '/')
            slash = i + 1;
    put_wide(ARG(2), p + 2 * at, slash - at);
    uint32_t dot = len;
    for (uint32_t i = len; i > slash; --i)
        if (rd16(p + 2 * (i - 1)) == '.')
        {
            dot = i - 1;
            break;
        }
    put_wide(ARG(3), p + 2 * slash, dot - slash);
    put_wide(ARG(4), p + 2 * dot, len - dot);
    RETC(0);
}

/* _snwprintf(buf, n, fmt, ...): wide printf isn't had here (CE calls it only for its crash report):
 * the result is empty, said once in the log */
static void sh__snwprintf(Guest* g)
{
    static int said;
    if (!said++)
        rt_log("[recomp] _snwprintf from %08x: wide printf isn't supported; the result is empty\n", rd32(g->esp));
    if (ARG(0) && ARG(1))
        wr16(ARG(0), 0);
    RETC(0);
}

/* _makepath(out, drive, dir, fname, ext) */
static void sh__makepath(Guest* g)
{
    char out[1024];
    size_t n = 0;
    out[0] = 0;
    if (ARG(1) && rd8(ARG(1)))
        n += (size_t)snprintf(out + n, sizeof out - n, "%c:", rd8(ARG(1)));
    if (ARG(2) && rd8(ARG(2)))
    {
        const char* d = ARGS(2);
        n += (size_t)snprintf(out + n, sizeof out - n, "%s", d);
        char last = d[strlen(d) - 1];
        if (last != '\\' && last != '/' && n + 1 < sizeof out)
            out[n++] = '\\', out[n] = 0;
    }
    if (ARG(3) && rd8(ARG(3)))
        n += (size_t)snprintf(out + n, sizeof out - n, "%s", ARGS(3));
    if (ARG(4) && rd8(ARG(4)))
    {
        const char* e = ARGS(4);
        n += (size_t)snprintf(out + n, sizeof out - n, "%s%s", e[0] == '.' ? "" : ".", e);
    }
    memcpy(GUEST_PTR(ARG(0)), out, strlen(out) + 1);
    RETC(0);
}

/* --- printing ---------------------------------------------------------------------------------- */
/* _vsnprintf(buf, n, fmt, va_list): -1 when it does not fit (the MSVC rule), no NUL then */
static void sh__vsnprintf(Guest* g)
{
    uint32_t buf = ARG(0), n = ARG(1);
    char* s = format_all(ARG(2), ARG(3));
    size_t len = strlen(s);
    if (len < n)
    {
        memcpy(GUEST_PTR(buf), s, len + 1);
        free(s);
        RETC((uint32_t)len);
    }
    if (n)
        memcpy(GUEST_PTR(buf), s, n);
    free(s);
    RETC(0xFFFFFFFFu);
}

static void sh_sprintf(Guest* g)
{
    char* s = format_all(ARG(1), g->esp + 12);
    size_t len = strlen(s);
    memcpy(GUEST_PTR(ARG(0)), s, len + 1);
    free(s);
    RETC((uint32_t)len);
}

static void sh_printf(Guest* g)
{
    char* s = format_all(ARG(0), g->esp + 8);
    size_t len = strlen(s);
    fputs(s, stdout);
    free(s);
    RETC((uint32_t)len);
}

static void sh_fprintf(Guest* g)
{
    char* s = format_all(ARG(1), g->esp + 12);
    int r = write_stream(ARG(0), s, strlen(s));
    free(s);
    RETC((uint32_t)r);
}

static void sh_vfprintf(Guest* g)
{
    char* s = format_all(ARG(1), ARG(2));
    int r = write_stream(ARG(0), s, strlen(s));
    free(s);
    RETC((uint32_t)r);
}

static void sh_fputc(Guest* g)
{
    char c = (char)(ARG(0) & 0xFF);
    RETC(write_stream(ARG(1), &c, 1) < 0 ? 0xFFFFFFFFu : (uint32_t)(uint8_t)c);
}

static void sh_fputs(Guest* g) { RETC(write_stream(ARG(1), ARGS(0), strlen(ARGS(0))) < 0 ? 0xFFFFFFFFu : 0); }

/* fwrite(data, size, count, f) */
static void sh_fwrite(Guest* g)
{
    uint64_t n = (uint64_t)ARG(1) * ARG(2);
    if (!n || write_stream(ARG(3), GUEST_PTR(ARG(0)), (size_t)n) < 0)
        RETC(0);
    RETC(ARG(2));
}

static const ShimDef MSVCRT[] = {
    { "msvcrt.dll", "__set_app_type", sh___set_app_type },
    { "msvcrt.dll", "__setusermatherr", sh___setusermatherr },
    { "msvcrt.dll", "__p__fmode", sh___p__fmode },
    { "msvcrt.dll", "__p__commode", sh___p__commode },
    { "msvcrt.dll", "__p__acmdln", sh___p__acmdln },
    { "msvcrt.dll", "__getmainargs", sh___getmainargs },
    { "msvcrt.dll", "_errno", sh__errno },
    { "msvcrt.dll", "_initterm", sh__initterm },
    { "msvcrt.dll", "_onexit", sh__onexit },
    { "msvcrt.dll", "_cexit", sh__cexit },
    { "msvcrt.dll", "exit", sh_exit },
    { "msvcrt.dll", "abort", sh_abort },
    { "msvcrt.dll", "_amsg_exit", sh__amsg_exit },
    { "msvcrt.dll", "signal", sh_signal },
    { "msvcrt.dll", "getenv", sh_getenv },
    { "msvcrt.dll", "_beginthreadex", sh__beginthreadex },
    { "msvcrt.dll", "_endthreadex", sh__endthreadex },
    { "msvcrt.dll", "malloc", sh_malloc },
    { "msvcrt.dll", "calloc", sh_calloc },
    { "msvcrt.dll", "free", sh_free },
    { "msvcrt.dll", "realloc", sh_realloc },
    { "msvcrt.dll", "memcpy", sh_memcpy },
    { "msvcrt.dll", "memmove", sh_memmove },
    { "msvcrt.dll", "memset", sh_memset },
    { "msvcrt.dll", "memcmp", sh_memcmp },
    { "msvcrt.dll", "strlen", sh_strlen },
    { "msvcrt.dll", "strcmp", sh_strcmp },
    { "msvcrt.dll", "strncmp", sh_strncmp },
    { "msvcrt.dll", "strchr", sh_strchr },
    { "msvcrt.dll", "strtol", sh_strtol },
    { "msvcrt.dll", "strtoul", sh_strtoul },
    { "msvcrt.dll", "atof", sh_atof },
    { "msvcrt.dll", "_strdup", sh__strdup },
    { "msvcrt.dll", "_ismbblead", sh__ismbblead },
    { "msvcrt.dll", "_splitpath", sh__splitpath },
    { "msvcrt.dll", "_wsplitpath", sh__wsplitpath },
    { "msvcrt.dll", "_snwprintf", sh__snwprintf },
    { "msvcrt.dll", "_makepath", sh__makepath },
    { "msvcrt.dll", "_vsnprintf", sh__vsnprintf },
    { "msvcrt.dll", "sprintf", sh_sprintf },
    { "msvcrt.dll", "printf", sh_printf },
    { "msvcrt.dll", "fprintf", sh_fprintf },
    { "msvcrt.dll", "vfprintf", sh_vfprintf },
    { "msvcrt.dll", "fputc", sh_fputc },
    { "msvcrt.dll", "fputs", sh_fputs },
    { "msvcrt.dll", "fwrite", sh_fwrite },
    { NULL, NULL, NULL },
};

void msvcrt_init(void) { thunk_register(MSVCRT); }

void msvcrt_bind(const char* exe_guest_path)
{
    g_iob = gheap_alloc(3 * 32, 1);
    g_fmode = gheap_alloc(4, 1);
    g_commode = gheap_alloc(4, 1);
    g_errno = gheap_alloc(4, 1);
    /* the command line: the exe, quoted, as Windows writes it */
    char cmd[700];
    snprintf(cmd, sizeof cmd, "\"%s\"", exe_guest_path);
    g_acmdln = gheap_alloc(4, 1);
    wr32(g_acmdln, gheap_strdup(cmd));
    g_argv = gheap_alloc(8, 1);
    wr32(g_argv, gheap_strdup(exe_guest_path));
    g_envp = gheap_alloc(4, 1); /* an empty environment */
    g_initenv = gheap_alloc(4, 1);
    wr32(g_initenv, g_envp);
    pe_bind_import(rt_image_base, "msvcrt.dll", "_iob", g_iob);
    pe_bind_import(rt_image_base, "msvcrt.dll", "__initenv", g_initenv);
}
