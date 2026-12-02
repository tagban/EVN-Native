/* Host files, with zip files read in place. See vfile.h. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "vfile.h"

/* -1: the platform's error stands (plat_error); else ours */
static RT_TLS int t_err = -1;

PlatError vf_error(void) { return t_err >= 0 ? (PlatError)t_err : plat_error(); }

/* --- a lock for the zips and the decoded members (the game's threads and the shell's) ----------- */
static volatile uint32_t g_lock;
static void lock(void)
{
    while (plat_atomic_cas32(&g_lock, 0, 1) != 0)
        plat_yield();
}
static void unlock(void) { plat_atomic_cas32(&g_lock, 1, 0); }

/* --- zip files ----------------------------------------------------------------------------------- */
typedef struct
{
    char* name; /* in the zip, UTF-8, '/' between folders, no '/' at the end */
    int is_dir;
    uint16_t method;
    uint32_t csize, usize, local;
} ZEnt;

typedef struct Zip
{
    char* path;
    PlatStat st;
    ZEnt* e;
    unsigned n, cap;
    int bad; /* not a zip: not looked at again */
    struct Zip* next;
} Zip;
static Zip* g_zips;

static int is_sep(char c) { return c == '/' || c == '\\'; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* a zip by its name: .zip, or a plug-in's own extension, each a zip under another name (docs/PLAN.md,
 * *One extension per game*): .evn (EV Nova), .evo (EV Override), .ev (Escape Velocity) */
static int ends_zip(const char* s, size_t len)
{
    static const char* const Z[] = { ".zip", ".evn", ".evo", ".ev" };
    for (unsigned k = 0; k < sizeof Z / sizeof Z[0]; ++k)
    {
        size_t n = strlen(Z[k]), i;
        if (len <= n)
            continue;
        for (i = 0; i < n && lower((unsigned char)s[len - n + i]) == Z[k][i]; ++i)
            ;
        if (i == n)
            return 1;
    }
    return 0;
}

/* code page 437 (a zip's names unless it says UTF-8), 0x80-0xFF */
static const uint16_t CP437[128] = { 0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC,
    0xC4, 0xC5, 0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192, 0xE1,
    0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0x2310, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB, 0x2591, 0x2592, 0x2593,
    0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510, 0x2514,
    0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C,
    0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584,
    0x258C, 0x2590, 0x2580, 0x3B1, 0xDF, 0x393, 0x3C0, 0x3A3, 0x3C3, 0xB5, 0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E,
    0x3C6, 0x3B5, 0x2229, 0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7, 0x221A,
    0x207F, 0xB2, 0x25A0, 0xA0 };

static int valid_utf8(const uint8_t* s, size_t n)
{
    for (size_t i = 0; i < n;)
    {
        unsigned c = s[i], k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 9;
        if (k == 9 || (k && i + k >= n)) /* a bad lead byte, or cut short */
            return 0;
        for (unsigned j = 1; j <= k; ++j)
            if ((s[i + j] & 0xC0) != 0x80)
                return 0;
        i += k + 1;
    }
    return 1;
}

/* a member's name as UTF-8: as it is when the zip says so (or it already is), else from 437 */
static char* zname(const uint8_t* s, size_t n, int utf8)
{
    char* out = (char*)malloc(n * 3 + 1);
    size_t o = 0;
    if (utf8 || valid_utf8(s, n))
        memcpy(out, s, n), o = n;
    else
        for (size_t i = 0; i < n; ++i)
        {
            unsigned c = s[i] < 0x80 ? s[i] : CP437[s[i] - 0x80];
            if (c < 0x80)
                out[o++] = (char)c;
            else if (c < 0x800)
                out[o++] = (char)(0xC0 | c >> 6), out[o++] = (char)(0x80 | (c & 0x3F));
            else
                out[o++] = (char)(0xE0 | c >> 12), out[o++] = (char)(0x80 | ((c >> 6) & 0x3F)), out[o++] = (char)(0x80 | (c & 0x3F));
        }
    out[o] = 0;
    for (char* p = out; *p; ++p)
        if (*p == '\\')
            *p = '/';
    while (o && out[o - 1] == '/')
        out[--o] = 0;
    return out;
}

/* names in any case, as Windows finds them */
static int ci_ncmp(const char* a, const char* b, size_t n)
{
    for (size_t i = 0; i < n; ++i)
    {
        int x = lower((unsigned char)a[i]), y = lower((unsigned char)b[i]);
        if (x != y || !x)
            return x - y;
    }
    return 0;
}
static int ci_cmp(const char* a, const char* b) { return ci_ncmp(a, b, (size_t)-1); }

static int ent_cmp(const void* a, const void* b) { return ci_cmp(((const ZEnt*)a)->name, ((const ZEnt*)b)->name); }

static ZEnt* zfind(Zip* z, const char* name)
{
    ZEnt key = { (char*)name };
    return (ZEnt*)bsearch(&key, z->e, z->n, sizeof *z->e, ent_cmp);
}

static void zadd(Zip* z, char* name, int is_dir, uint16_t method, uint32_t csize, uint32_t usize, uint32_t local)
{
    if (z->n == z->cap)
        z->e = (ZEnt*)realloc(z->e, (z->cap = z->cap ? z->cap * 2 : 64) * sizeof *z->e);
    ZEnt* e = &z->e[z->n++];
    e->name = name, e->is_dir = is_dir, e->method = method, e->csize = csize, e->usize = usize, e->local = local;
}

/* the central directory, read into z; 0 if it isn't a zip */
static int zindex(Zip* z)
{
    PlatFile* f = plat_file_open(z->path, PLAT_READ);
    if (!f)
        return 0;
    int64_t size = plat_file_size(f);
    size_t tail = size < 65557 ? (size_t)size : 65557;
    uint8_t* t = (uint8_t*)malloc(tail ? tail : 1), *cd = NULL;
    int ok = 0;
    if (size < 22 || plat_file_seek(f, size - (int64_t)tail, 0) < 0 || plat_file_read(f, t, (uint32_t)tail) != (int64_t)tail)
        goto done;
    const uint8_t* eocd = NULL;
    for (size_t i = tail - 22 + 1; i-- > 0;)
        if (le32(t + i) == 0x06054b50)
        {
            eocd = t + i;
            break;
        }
    if (!eocd)
        goto done;
    uint32_t cd_size = le32(eocd + 12), cd_off = le32(eocd + 16);
    unsigned count = le16(eocd + 10);
    if ((int64_t)cd_off + cd_size > size || !(cd = (uint8_t*)malloc(cd_size ? cd_size : 1)))
        goto done;
    if (plat_file_seek(f, cd_off, 0) < 0 || plat_file_read(f, cd, cd_size) != (int64_t)cd_size)
        goto done;
    size_t p = 0;
    for (unsigned i = 0; i < count && p + 46 <= cd_size && le32(cd + p) == 0x02014b50; ++i)
    {
        const uint8_t* h = cd + p;
        size_t nlen = le16(h + 28), xlen = le16(h + 30), clen = le16(h + 32);
        if (p + 46 + nlen > cd_size)
            break;
        char* name = zname(h + 46, nlen, (le16(h + 8) & 0x800) != 0);
        int dir = nlen && (h[46 + nlen - 1] == '/' || h[46 + nlen - 1] == '\\');
        if (name[0])
            zadd(z, name, dir, le16(h + 10), le32(h + 20), le32(h + 24), le32(h + 42));
        else
            free(name);
        p += 46 + nlen + xlen + clen;
    }
    /* the folders the names go through, where the zip doesn't list them itself */
    unsigned files = z->n;
    qsort(z->e, z->n, sizeof *z->e, ent_cmp);
    for (unsigned i = 0; i < files; ++i)
    {
        char* s = strdup(z->e[i].name);
        for (char* q = strrchr(s, '/'); q; q = strrchr(s, '/'))
        {
            *q = 0;
            int have = 0;
            for (unsigned k = 0; k < z->n && !have; ++k) /* a few hundred names: a scan will do */
                have = !ci_cmp(z->e[k].name, s);
            if (have)
                break;
            zadd(z, strdup(s), 1, 0, 0, 0, 0);
        }
        free(s);
    }
    qsort(z->e, z->n, sizeof *z->e, ent_cmp);
    ok = 1;
done:
    free(t);
    free(cd);
    plat_file_close(f);
    return ok;
}

/* the zip at path (a file), indexed the first time; NULL if it isn't one. Call locked. */
static Zip* zget(const char* path, const PlatStat* st)
{
    for (Zip* z = g_zips; z; z = z->next)
        if (!strcmp(z->path, path))
            return z->bad ? NULL : z;
    Zip* z = (Zip*)calloc(1, sizeof *z);
    z->path = strdup(path);
    z->st = *st;
    z->bad = !zindex(z);
    z->next = g_zips;
    g_zips = z;
    return z->bad ? NULL : z;
}

/* A host path through a zip: the zip, and the member's name in it ("" for the zip's top). NULL when
 * no part of the path is a zip file. Call locked. */
static Zip* zsplit(const char* host, char* member, size_t n)
{
    size_t len = strlen(host);
    for (size_t i = 5; i <= len; ++i)
    {
        if (i < len && !is_sep(host[i]))
            continue;
        if (!ends_zip(host, i))
            continue;
        char zp[1400];
        PlatStat st;
        if (i >= sizeof zp)
            return NULL;
        memcpy(zp, host, i);
        zp[i] = 0;
        if (!plat_stat(zp, &st) || st.is_dir)
            continue;
        Zip* z = zget(zp, &st);
        if (!z)
            return NULL;
        const char* rest = host + i;
        while (is_sep(*rest))
            rest++;
        if (strlen(rest) + 1 > n)
            return NULL;
        size_t o = 0;
        for (; *rest; ++rest)
            member[o++] = is_sep(*rest) ? '/' : *rest;
        while (o && member[o - 1] == '/')
            o--;
        member[o] = 0;
        return z;
    }
    return NULL;
}

/* a path that may be a zip or inside one: a part of it ends in a zip's extension (ends_zip's: a
 * plug-in's .evn, .evo and .ev too) */
static int maybe_zip(const char* host)
{
    size_t len = strlen(host);
    for (size_t i = 1; i <= len; ++i)
        if ((i == len || is_sep(host[i])) && ends_zip(host, i))
            return 1;
    return 0;
}

/* hidden in a zip: Mac zips' resource forks and Finder files */
static int hidden(const char* name)
{
    const char* base = strrchr(name, '/');
    base = base ? base + 1 : name;
    return !strncmp(name, "__MACOSX", 8) || !strncmp(base, "._", 2) || !strcmp(base, ".DS_Store");
}

/* --- names in any case --------------------------------------------------------------------------- */
/* Windows matches file names without case, and the game and its plug-ins count on it ("Nova Files"
 * here, "nova files" there; a TC's "Plug-Ins"). A disk that tells cases apart (Linux's, as a rule)
 * doesn't, so a path that isn't there as written is looked up again a part at a time, without case.
 * Only on a miss: a disk that ignores case never gets here for a file that's there. ASCII letters
 * only, as the names the game asks for are. */
#ifndef _WIN32
static int name_ieq(const char* a, const char* b, size_t n)
{
    if (strlen(a) != n)
        return 0;
    for (size_t i = 0; i < n; ++i)
        if (lower((unsigned char)a[i]) != lower((unsigned char)b[i]))
            return 0;
    return 1;
}

/* host as the disk spells it, into out: 1 when every part is there, or with tail, every part but
 * the last (a file or folder to make, kept as written). Past a file (a zip), the rest is kept as
 * written; the zip matches its members without case itself. */
static int spell(const char* host, char* out, size_t n, int tail)
{
    size_t len = strlen(host), o = 0, i = 0;
    if (len + 1 > n)
        return 0;
    if (is_sep(host[0]))
        out[o++] = host[i++];
    out[o] = 0;
    while (i < len)
    {
        while (i < len && is_sep(host[i]))
            i++;
        size_t s = i;
        while (i < len && !is_sep(host[i]))
            i++;
        size_t cl = i - s, at = o;
        if (!cl)
            break;
        while (i < len && is_sep(host[i]))
            i++;
        int last = i >= len;
        if (o && !is_sep(out[o - 1]))
            out[o++] = plat_path_sep;
        if (o + cl + 1 > n)
            return 0;
        memcpy(out + o, host + s, cl);
        out[o + cl] = 0;
        PlatStat st;
        int there = plat_stat(out, &st);
        if (!there)
        {
            /* the folder so far ("." when there's none), for a name that differs only in case */
            char keep = out[at];
            out[at] = 0;
            PlatDir* d = plat_dir_open(at ? out : ".");
            out[at] = keep;
            char best[512] = "";
            for (const char* e; d && (e = plat_dir_next(d));)
                if (name_ieq(e, host + s, cl) && (!best[0] || strcmp(e, best) < 0)) /* the same pick every time */
                    snprintf(best, sizeof best, "%s", e);
            if (d)
                plat_dir_close(d);
            if (!best[0])
            {
                if (tail && last)
                    return 1;
                return 0;
            }
            size_t bl = strlen(best);
            if (o + bl + 1 > n)
                return 0;
            memcpy(out + o, best, bl + 1);
            cl = bl;
            there = plat_stat(out, &st);
        }
        o += cl;
        if (there && !st.is_dir && !last)
        {
            if (o + 1 + (len - i) + 1 > n)
                return 0;
            out[o++] = plat_path_sep;
            memcpy(out + o, host + i, len - i + 1);
            return 1;
        }
    }
    return 1;
}
#endif

int vf_spell(char* host, size_t n, int tail)
{
#ifndef _WIN32
    char out[1400];
    if (n > sizeof out)
        n = sizeof out;
    if (!spell(host, out, n, tail) || !strcmp(out, host))
        return 0;
    snprintf(host, n, "%s", out);
    return 1;
#else
    (void)host, (void)n, (void)tail;
    return 0;
#endif
}

/* After a miss, the error Windows would give: e (the miss as written), but a file missing from a
 * folder that's there in another case ("nova files\x" by "Nova Files") is a missing file. */
static void miss(const char* host, PlatError e)
{
    char fixed[1400];
    snprintf(fixed, sizeof fixed, "%s", host);
    if (e == PLAT_PATH_NOT_FOUND && vf_spell(fixed, sizeof fixed, 1))
        e = PLAT_NOT_FOUND;
    t_err = (int)e;
}

/* --- stat and folders ---------------------------------------------------------------------------- */
static int stat_as_written(const char* host, PlatStat* st);

int vf_stat(const char* host, PlatStat* st)
{
    if (stat_as_written(host, st))
        return 1;
    PlatError e = vf_error();
    char fixed[1400];
    snprintf(fixed, sizeof fixed, "%s", host);
    if (vf_spell(fixed, sizeof fixed, 0) && stat_as_written(fixed, st))
        return 1;
    miss(host, e);
    return 0;
}

static int stat_as_written(const char* host, PlatStat* st)
{
    t_err = -1;
    if (plat_stat(host, st))
    {
        if (!st->is_dir && ends_zip(host, strlen(host)))
        {
            lock();
            Zip* z = zget(host, st);
            unlock();
            if (z)
                st->is_dir = 1, st->size = 0;
        }
        return 1;
    }
    if (!maybe_zip(host))
        return 0;
    char m[1024];
    lock();
    Zip* z = zsplit(host, m, sizeof m);
    ZEnt* e = z && m[0] && !hidden(m) ? zfind(z, m) : NULL;
    if (e)
    {
        *st = z->st;
        st->is_dir = e->is_dir;
        st->size = e->is_dir ? 0 : e->usize;
        st->readonly = 1;
    }
    unlock();
    if (!e && z)
        t_err = PLAT_NOT_FOUND;
    return e != NULL;
}

struct VfDir
{
    PlatDir* d;
    char** names;
    unsigned n, next;
};

static VfDir* dir_as_written(const char* host);

VfDir* vf_dir_open(const char* host)
{
    VfDir* d = dir_as_written(host);
    if (d)
        return d;
    PlatError e = vf_error();
    char fixed[1400];
    snprintf(fixed, sizeof fixed, "%s", host);
    if (vf_spell(fixed, sizeof fixed, 0) && (d = dir_as_written(fixed)))
        return d;
    t_err = (int)e;
    return NULL;
}

static VfDir* dir_as_written(const char* host)
{
    t_err = -1;
    PlatDir* pd = plat_dir_open(host);
    if (pd)
    {
        VfDir* d = (VfDir*)calloc(1, sizeof *d);
        d->d = pd;
        return d;
    }
    if (!maybe_zip(host))
        return NULL;
    char m[1024];
    lock();
    Zip* z = zsplit(host, m, sizeof m);
    ZEnt* at = z && m[0] ? zfind(z, m) : NULL;
    VfDir* d = NULL;
    if (z && (!m[0] || (at && at->is_dir)))
    {
        d = (VfDir*)calloc(1, sizeof *d);
        size_t ml = strlen(m);
        for (unsigned i = 0; i < z->n; ++i)
        {
            const char* nm = z->e[i].name;
            if (ml && (ci_ncmp(nm, m, ml) || nm[ml] != '/'))
                continue;
            const char* rest = nm + (ml ? ml + 1 : 0);
            if (!*rest || strchr(rest, '/') || hidden(nm))
                continue;
            d->names = (char**)realloc(d->names, (d->n + 1) * sizeof *d->names);
            d->names[d->n++] = strdup(rest);
        }
    }
    unlock();
    if (!d)
        t_err = z ? PLAT_PATH_NOT_FOUND : -1;
    return d;
}

const char* vf_dir_next(VfDir* d)
{
    if (d->d)
        return plat_dir_next(d->d);
    return d->next < d->n ? d->names[d->next++] : NULL;
}

void vf_dir_close(VfDir* d)
{
    if (!d)
        return;
    if (d->d)
        plat_dir_close(d->d);
    for (unsigned i = 0; i < d->n; ++i)
        free(d->names[i]);
    free(d->names);
    free(d);
}

/* --- members, decoded ---------------------------------------------------------------------------- */
typedef struct Mem
{
    Zip* z;
    const ZEnt* e;
    uint8_t* data;
    size_t size;
    int refs;
    uint64_t used;
    struct Mem* next;
} Mem;
static Mem* g_mem;
static uint64_t g_tick;
#define KEEP_BYTES (64u << 20) /* decoded members kept, closed, for the next open */

/* decodes a member: the bytes, or NULL. Call locked. */
static Mem* mem_get(Zip* z, const ZEnt* e)
{
    for (Mem* m = g_mem; m; m = m->next)
        if (m->z == z && m->e == e)
        {
            m->refs++, m->used = ++g_tick;
            return m;
        }
    if (e->method != 0 && e->method != 8)
    {
        fprintf(stderr, "[vfile] %s in %s: compression method %u isn't read\n", e->name, z->path, e->method);
        return NULL;
    }
    PlatFile* f = plat_file_open(z->path, PLAT_READ);
    uint8_t lh[30], *in = NULL, *out = NULL;
    Mem* m = NULL;
    if (!f || plat_file_seek(f, e->local, 0) < 0 || plat_file_read(f, lh, 30) != 30 || le32(lh) != 0x04034b50)
        goto done;
    if (plat_file_seek(f, (int64_t)e->local + 30 + le16(lh + 26) + le16(lh + 28), 0) < 0)
        goto done;
    in = (uint8_t*)malloc(e->csize ? e->csize : 1);
    out = (uint8_t*)malloc(e->usize ? e->usize : 1);
    if (!in || !out || plat_file_read(f, in, e->csize) != (int64_t)e->csize)
        goto done;
    if (e->method == 0)
    {
        if (e->csize != e->usize)
            goto done;
        memcpy(out, in, e->usize);
    }
    else if (inflate_raw(in, e->csize, out, e->usize) != e->usize)
    {
        fprintf(stderr, "[vfile] %s in %s: damaged\n", e->name, z->path);
        goto done;
    }
    m = (Mem*)calloc(1, sizeof *m);
    m->z = z, m->e = e, m->data = out, m->size = e->usize, m->refs = 1, m->used = ++g_tick;
    m->next = g_mem;
    g_mem = m;
    out = NULL;
done:
    if (f)
        plat_file_close(f);
    free(in);
    free(out);
    return m;
}

/* lets go of a member; the oldest closed ones go while they hold more than KEEP_BYTES. Locked. */
static void mem_put(Mem* m)
{
    m->refs--;
    for (;;)
    {
        uint64_t kept = 0;
        Mem *old = NULL, **old_at = NULL;
        for (Mem **pp = &g_mem; *pp; pp = &(*pp)->next)
            if (!(*pp)->refs)
            {
                kept += (*pp)->size;
                if (!old || (*pp)->used < old->used)
                    old = *pp, old_at = pp;
            }
        if (kept <= KEEP_BYTES || !old)
            return;
        *old_at = old->next;
        free(old->data);
        free(old);
    }
}

/* --- files --------------------------------------------------------------------------------------- */
struct VfFile
{
    PlatFile* f;
    Mem* m;
    int64_t pos;
};

static VfFile* open_as_written(const char* host, int flags);

VfFile* vf_open(const char* host, int flags)
{
    char fixed[1400];
    snprintf(fixed, sizeof fixed, "%s", host);
    PlatStat st;
    /* to make a file: first the one there in another case, as Windows would open */
    if ((flags & PLAT_CREATE) && !plat_stat(host, &st) && vf_spell(fixed, sizeof fixed, 1))
        return open_as_written(fixed, flags);
    VfFile* f = open_as_written(host, flags);
    if (f || (flags & PLAT_CREATE))
        return f;
    PlatError e = vf_error();
    if (vf_spell(fixed, sizeof fixed, 0) && (f = open_as_written(fixed, flags)))
        return f;
    miss(host, e);
    return NULL;
}

static VfFile* open_as_written(const char* host, int flags)
{
    t_err = -1;
    PlatFile* pf = plat_file_open(host, flags);
    if (pf)
    {
        VfFile* f = (VfFile*)calloc(1, sizeof *f);
        f->f = pf;
        return f;
    }
    if (!maybe_zip(host))
        return NULL;
    PlatError pe = plat_error();
    char nm[1024];
    lock();
    Zip* z = zsplit(host, nm, sizeof nm);
    ZEnt* e = z && nm[0] && !hidden(nm) ? zfind(z, nm) : NULL;
    Mem* m = NULL;
    if (e && !e->is_dir && !(flags & (PLAT_WRITE | PLAT_TRUNCATE)))
        m = mem_get(z, e);
    unlock();
    if (!m)
    {
        t_err = !z ? (int)pe : !e ? PLAT_NOT_FOUND : PLAT_ACCESS; /* in a zip: read only */
        return NULL;
    }
    VfFile* f = (VfFile*)calloc(1, sizeof *f);
    f->m = m;
    return f;
}

int64_t vf_read(VfFile* f, void* buf, uint32_t n)
{
    if (f->f)
        return plat_file_read(f->f, buf, n);
    int64_t left = (int64_t)f->m->size - f->pos;
    if (left <= 0)
        return 0;
    if ((int64_t)n > left)
        n = (uint32_t)left;
    memcpy(buf, f->m->data + f->pos, n);
    f->pos += n;
    return n;
}

int64_t vf_write(VfFile* f, const void* buf, uint32_t n)
{
    if (f->f)
        return plat_file_write(f->f, buf, n);
    t_err = PLAT_ACCESS;
    return -1;
}

int64_t vf_seek(VfFile* f, int64_t offset, int whence)
{
    if (f->f)
        return plat_file_seek(f->f, offset, whence);
    int64_t at = whence == 0 ? offset : whence == 1 ? f->pos + offset : (int64_t)f->m->size + offset;
    if (at < 0)
        return -1;
    return f->pos = at;
}

int64_t vf_size(VfFile* f) { return f->f ? plat_file_size(f->f) : (int64_t)f->m->size; }

int vf_truncate(VfFile* f)
{
    if (f->f)
        return plat_file_truncate(f->f);
    t_err = PLAT_ACCESS;
    return 0;
}

int vf_flush(VfFile* f) { return f->f ? plat_file_flush(f->f) : 1; }

void vf_close(VfFile* f)
{
    if (!f)
        return;
    if (f->f)
        plat_file_close(f->f);
    else
    {
        lock();
        mem_put(f->m);
        unlock();
    }
    free(f);
}

unsigned char* vf_load(const char* host, size_t* size)
{
    VfFile* f = vf_open(host, PLAT_READ);
    if (!f)
        return NULL;
    int64_t n = vf_size(f);
    unsigned char* buf = n >= 0 && n < (1ll << 31) ? (unsigned char*)malloc(n ? (size_t)n : 1) : NULL;
    if (buf && vf_read(f, buf, (uint32_t)n) != n)
    {
        free(buf);
        buf = NULL;
    }
    vf_close(f);
    if (buf)
        *size = (size_t)n;
    return buf;
}
