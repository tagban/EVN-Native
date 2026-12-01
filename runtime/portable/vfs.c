/* Guest paths to host paths. See vfs.h. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "vfile.h"
#include "vfs.h"

static char g_cwd[512] = "C:\\";
/* as many as asked for: an edition mounts each plug-in it loads as one */
static struct Mount
{
    char guest[512];
    char host[1024];
} * g_mounts;
static unsigned g_nmounts, g_mounts_cap;

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

void vfs_init(const char* guest_cwd)
{
    char full[512];
    if (guest_cwd && vfs_full_path(guest_cwd, full, sizeof full))
        snprintf(g_cwd, sizeof g_cwd, "%s", full);
}

void vfs_mount(const char* guest_prefix, const char* host_prefix)
{
    if (g_nmounts == g_mounts_cap)
    {
        unsigned cap = g_mounts_cap ? g_mounts_cap * 2 : 16;
        struct Mount* m = (struct Mount*)realloc(g_mounts, cap * sizeof *m);
        if (!m)
            return;
        g_mounts = m, g_mounts_cap = cap;
    }
    if (!vfs_full_path(guest_prefix, g_mounts[g_nmounts].guest, sizeof g_mounts[0].guest))
        return;
    snprintf(g_mounts[g_nmounts].host, sizeof g_mounts[0].host, "%s", host_prefix);
    g_nmounts++;
}

void vfs_mount_entry(const char* guest_dir, const char* host_name, const char* host_path)
{
    char name[300], guest[1024];
    vfs_guest_name(host_name, name, sizeof name);
    snprintf(guest, sizeof guest, "%s\\%s", guest_dir, name);
    vfs_mount(guest, host_path);
}

void vfs_mounts_in(const char* guest_dir, void (*fn)(void* ctx, const char* name, const char* host), void* ctx)
{
    char full[1024];
    if (!vfs_full_path(guest_dir, full, sizeof full))
        return;
    size_t l = strlen(full);
    size_t start = full[l - 1] == '\\' ? l : l + 1; /* the root ends in its backslash; nothing else does */
    for (unsigned i = 0; i < g_nmounts; ++i)
    {
        const char* m = g_mounts[i].guest;
        if (strlen(m) <= start || (start > l && m[l] != '\\') || strchr(m + start, '\\'))
            continue;
        int match = 1;
        for (size_t k = 0; k < l && match; ++k)
            match = lower((unsigned char)full[k]) == lower((unsigned char)m[k]);
        if (match)
            fn(ctx, m + start, g_mounts[i].host);
    }
}

/* Appends one path onto an absolute one ("C:\a\b"), resolving ".", "..", empty components and
 * both separators. The drive root keeps its trailing backslash ("C:\"); nothing else does. */
static int join(char* out, size_t n, const char* base, const char* rel)
{
    char buf[1024];
    size_t len = strlen(base);
    if (len >= sizeof buf)
        return 0;
    memcpy(buf, base, len + 1);
    if (len > 3 && buf[len - 1] == '\\')
        buf[--len] = 0;
    const char* p = rel;
    while (*p)
    {
        while (*p == '\\' || *p == '/')
            p++;
        const char* e = p;
        while (*e && *e != '\\' && *e != '/')
            e++;
        size_t c = (size_t)(e - p);
        if (c == 0)
            break;
        if (c == 1 && p[0] == '.')
        {
        }
        else if (c == 2 && p[0] == '.' && p[1] == '.')
        {
            char* s = strrchr(buf, '\\');
            if (s && s > buf + 2)
                *s = 0, len = (size_t)(s - buf);
            else
                buf[3] = 0, len = 3; /* stays at the root */
        }
        else
        {
            if (len + c + 2 >= sizeof buf)
                return 0;
            if (buf[len - 1] != '\\')
                buf[len++] = '\\';
            memcpy(buf + len, p, c);
            len += c;
            buf[len] = 0;
        }
        p = e;
    }
    if (strlen(buf) + 1 > n)
        return 0;
    strcpy(out, buf);
    return 1;
}

int vfs_full_path(const char* guest, char* out, size_t n)
{
    char root[4] = "C:\\";
    if (((guest[0] >= 'A' && guest[0] <= 'Z') || (guest[0] >= 'a' && guest[0] <= 'z')) && guest[1] == ':')
    {
        root[0] = (char)(guest[0] & ~0x20);
        if (guest[2] == '\\' || guest[2] == '/')
            return join(out, n, root, guest + 2);
        /* "C:foo" - relative to that drive's current directory; there is only one */
        return join(out, n, g_cwd[0] == root[0] ? g_cwd : root, guest + 2);
    }
    if (guest[0] == '\\' || guest[0] == '/')
    {
        root[0] = g_cwd[0];
        return join(out, n, root, guest);
    }
    return join(out, n, g_cwd, guest);
}

/* Guest strings are code page 1252: bytes 0x80-0xFF become their Unicode code points in UTF-8
 * (the 0x80-0x9F block of 1252 is not special-cased yet, as in k32.c). */
static int to_utf8(const char* in, char* out, size_t n)
{
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)in; *p; ++p)
    {
        if (*p < 0x80)
        {
            if (o + 1 >= n)
                return 0;
            out[o++] = (char)*p;
        }
        else
        {
            if (o + 2 >= n)
                return 0;
            out[o++] = (char)(0xC0 | (*p >> 6));
            out[o++] = (char)(0x80 | (*p & 0x3F));
        }
    }
    out[o] = 0;
    return 1;
}

void vfs_guest_name(const char* utf8, char* out, size_t n)
{
    size_t o = 0;
    for (const unsigned char* p = (const unsigned char*)utf8; *p && o + 1 < n;)
    {
        unsigned c = *p++;
        if (c >= 0x80)
        {
            unsigned len = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            unsigned v = c & (0x3F >> len);
            for (unsigned k = 0; k < len && (*p & 0xC0) == 0x80; ++k)
                v = (v << 6) | (*p++ & 0x3F);
            c = v <= 0xFF ? v : '?';
        }
        out[o++] = (char)c;
    }
    out[o] = 0;
}

/* --- DAT overlays --------------------------------------------------------------------------------- */

/* One file an overlay supplies: its key (lower case, from the ROM or sound folder on, '\'
 * separators: "rom2\12\34.dat") and its host path. Open addressing over a power-of-two table. */
typedef struct
{
    char* key;
    char* host;
} Overlay;
static Overlay* g_ov;
static unsigned g_ov_cap, g_ov_n;
static int g_ov_trace = -1;

static uint32_t ov_hash(const char* s)
{
    uint32_t h = 2166136261u;
    for (; *s; ++s)
        h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static Overlay* ov_slot(const char* key)
{
    for (uint32_t i = ov_hash(key) & (g_ov_cap - 1);; i = (i + 1) & (g_ov_cap - 1))
        if (!g_ov[i].key || !strcmp(g_ov[i].key, key))
            return &g_ov[i];
}

static char* dup(const char* s)
{
    size_t l = strlen(s) + 1;
    char* d = (char*)malloc(l);
    memcpy(d, s, l);
    return d;
}

/* Adds key -> host unless an earlier overlay has the key. 1 if added. */
static int ov_add(const char* key, const char* host)
{
    if (2 * (g_ov_n + 1) > g_ov_cap)
    {
        Overlay* old = g_ov;
        unsigned old_cap = g_ov_cap;
        g_ov_cap = g_ov_cap ? g_ov_cap * 2 : 4096;
        g_ov = (Overlay*)calloc(g_ov_cap, sizeof *g_ov);
        for (unsigned i = 0; i < old_cap; ++i)
            if (old[i].key)
                *ov_slot(old[i].key) = old[i];
        free(old);
    }
    Overlay* s = ov_slot(key);
    if (s->key)
        return 0;
    s->key = dup(key);
    s->host = dup(host);
    g_ov_n++;
    return 1;
}

/* "rom", "rom2", "sound", "sound3", in any case: the folders the game's DAT paths go through. */
static int prefix_ci(const char* name, size_t len, const char* word)
{
    size_t k = strlen(word);
    if (len < k)
        return 0;
    for (size_t i = 0; i < k; ++i)
        if (lower((unsigned char)name[i]) != word[i])
            return 0;
    return 1;
}

static int dat_root(const char* name, size_t len)
{
    size_t k = prefix_ci(name, len, "rom") ? 3 : prefix_ci(name, len, "sound") ? 5 : 0;
    if (!k)
        return 0;
    for (size_t i = k; i < len; ++i)
        if (name[i] < '0' || name[i] > '9')
            return 0;
    return 1;
}

/* Every file under host (a ROM or sound folder or below), keyed by key + its relative path. */
static unsigned ov_scan(const char* host, const char* key, int depth)
{
    PlatDir* d = plat_dir_open(host);
    if (!d)
        return 0;
    unsigned added = 0;
    for (const char* e; (e = plat_dir_next(d));)
    {
        char name[256], sub_host[1400], sub_key[512];
        PlatStat st;
        snprintf(name, sizeof name, "%s", e);
        if (name[0] == '.')
            continue;
        snprintf(sub_host, sizeof sub_host, "%s%c%s", host, plat_path_sep, name);
        snprintf(sub_key, sizeof sub_key, "%s\\%s", key, name);
        for (char* p = sub_key; *p; ++p)
            *p = (char)lower((unsigned char)*p);
        if (!plat_stat(sub_host, &st))
            continue;
        if (st.is_dir)
            added += depth < 6 ? ov_scan(sub_host, sub_key, depth + 1) : 0;
        else
            added += (unsigned)ov_add(sub_key, sub_host);
    }
    plat_dir_close(d);
    return added;
}

/* The ROM or sound children of one overlay folder. -1 if it has none (then it is a folder of overlays). */
static long ov_add_one(const char* host_dir)
{
    PlatDir* d = plat_dir_open(host_dir);
    if (!d)
        return -1;
    long added = -1;
    for (const char* e; (e = plat_dir_next(d));)
    {
        char name[256], sub[1400];
        PlatStat st;
        snprintf(name, sizeof name, "%s", e);
        snprintf(sub, sizeof sub, "%s%c%s", host_dir, plat_path_sep, name);
        if (!dat_root(name, strlen(name)) || !plat_stat(sub, &st) || !st.is_dir)
            continue;
        char key[256];
        snprintf(key, sizeof key, "%s", name);
        for (char* p = key; *p; ++p)
            *p = (char)lower((unsigned char)*p);
        added = (added < 0 ? 0 : added) + (long)ov_scan(sub, key, 0);
    }
    plat_dir_close(d);
    return added;
}

static int by_name(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/* --- a version overlay ------------------------------------------------------------------------------
 * Another version of the game over the install: a folder with the files that version has and the
 * install does not (FFXiMain.dll, FFXi.dll, the top-level tables, ROM...), as the launcher keeps
 * them (xi-vault). Its files go into the same table as the DAT overlays, after them (a DAT overlay
 * wins), keyed by their path under the install; top-level files are found through g_game_root. */
static char g_game_root[1024]; /* the install's normalised guest path, lower case */

static int ov_add_version_dir(const char* host, const char* key, int depth)
{
    PlatDir* d = plat_dir_open(host);
    if (!d)
        return 0;
    int added = 0;
    for (const char* e; (e = plat_dir_next(d));)
    {
        char name[256], sub_host[1400], sub_key[512];
        PlatStat st;
        snprintf(name, sizeof name, "%s", e);
        if (name[0] == '.' || (!depth && !strcmp(name, "xi-version.json")))
            continue;
        snprintf(sub_host, sizeof sub_host, "%s%c%s", host, plat_path_sep, name);
        snprintf(sub_key, sizeof sub_key, "%s%s%s", key, key[0] ? "\\" : "", name);
        for (char* p = sub_key; *p; ++p)
            *p = (char)lower((unsigned char)*p);
        if (!plat_stat(sub_host, &st))
            continue;
        if (st.is_dir)
            added += depth < 6 ? ov_add_version_dir(sub_host, sub_key, depth + 1) : 0;
        else
            added += ov_add(sub_key, sub_host);
    }
    plat_dir_close(d);
    return added;
}

unsigned vfs_set_version(const char* guest_game, const char* host_dir)
{
    char full[1024];
    if (!vfs_full_path(guest_game, full, sizeof full))
        return 0;
    size_t l = strlen(full);
    while (l && full[l - 1] == '\\')
        full[--l] = 0;
    for (size_t i = 0; i <= l; ++i)
        g_game_root[i] = (char)lower((unsigned char)full[i]);
    return (unsigned)ov_add_version_dir(host_dir, "", 0);
}

unsigned vfs_add_overlay(const char* host_dir, void (*report)(const char* name, unsigned files))
{
    long direct = ov_add_one(host_dir);
    if (direct >= 0)
    {
        if (report)
            report(host_dir, (unsigned)direct);
        return (unsigned)direct;
    }
    /* a folder of overlays (XIPivot's layout: DATs\era-dats, DATs\<mod>, ...): each in name order */
    PlatDir* d = plat_dir_open(host_dir);
    if (!d)
        return 0;
    char** names = NULL;
    unsigned n = 0, cap = 0, total = 0;
    for (const char* e; (e = plat_dir_next(d));)
    {
        if (e[0] == '.')
            continue;
        if (n == cap)
            names = (char**)realloc(names, (cap = cap ? cap * 2 : 16) * sizeof *names);
        names[n++] = dup(e);
    }
    plat_dir_close(d);
    qsort(names, n, sizeof *names, by_name);
    for (unsigned i = 0; i < n; ++i)
    {
        char sub[1400];
        snprintf(sub, sizeof sub, "%s%c%s", host_dir, plat_path_sep, names[i]);
        long added = ov_add_one(sub);
        if (added >= 0)
        {
            total += (unsigned)added;
            if (report)
                report(names[i], (unsigned)added);
        }
        free(names[i]);
    }
    free(names);
    return total;
}

/* The key of an absolute guest path: from its first ROM or sound component on, lower case. */
static int ov_key(const char* full, char* key, size_t n)
{
    for (const char* p = full; (p = strchr(p, '\\'));)
    {
        const char* c = ++p;
        const char* e = c;
        while (*e && *e != '\\')
            e++;
        if (*e == '\\' && dat_root(c, (size_t)(e - c)))
        {
            size_t l = strlen(c);
            if (l + 1 > n)
                return 0;
            for (size_t i = 0; i <= l; ++i)
                key[i] = (char)lower((unsigned char)c[i]);
            return 1;
        }
    }
    return 0;
}

/* A path under the install, relative and lower case (a version overlay's top-level files). */
static int game_key(const char* full, char* key, size_t n)
{
    size_t r = strlen(g_game_root);
    if (!r || strlen(full) <= r + 1 || full[r] != '\\')
        return 0;
    for (size_t i = 0; i < r; ++i)
        if (lower((unsigned char)full[i]) != g_game_root[i])
            return 0;
    const char* rel = full + r + 1;
    size_t k = strlen(rel);
    if (k + 1 > n)
        return 0;
    for (size_t i = 0; i <= k; ++i)
        key[i] = (char)lower((unsigned char)rel[i]);
    return 1;
}

int vfs_overlay_path(const char* guest, char* host, size_t n)
{
    char full[1024], key[512];
    if (!g_ov_n || !vfs_full_path(guest, full, sizeof full) || !(ov_key(full, key, sizeof key) || game_key(full, key, sizeof key)))
        return 0;
    Overlay* s = ov_slot(key);
    if (g_ov_trace < 0)
        g_ov_trace = getenv("EVN_DATS_TRACE") && getenv("EVN_DATS_TRACE")[0] == '1';
    if (!s->key || strlen(s->host) + 1 > n)
        return 0;
    if (g_ov_trace)
        fprintf(stderr, "[dats] %s -> %s\n", full, s->host);
    strcpy(host, s->host);
    return 1;
}

int vfs_is_mount_ancestor(const char* guest)
{
    char full[1024];
    if (!vfs_full_path(guest, full, sizeof full))
        return 0;
    size_t l = strlen(full);
    while (l > 3 && full[l - 1] == '\\')
        full[--l] = 0;
    for (int i = 0; i < g_nmounts; ++i)
    {
        const char* m = g_mounts[i].guest;
        size_t ml = strlen(m);
        if (ml <= l)
            continue;
        int match = 1;
        for (size_t k = 0; k < l && match; ++k)
            match = lower((unsigned char)full[k]) == lower((unsigned char)m[k]);
        /* "C:\" is above everything on C:; "C:\users" above "C:\users\Player" */
        if (match && (full[l - 1] == '\\' || m[l] == '\\'))
            return 1;
    }
    return 0;
}

int vfs_host_path(const char* guest, char* host, size_t n)
{
    char full[1024], mapped[1400];
    if (!vfs_full_path(guest, full, sizeof full))
        return 0;
    if (vfs_overlay_path(full, host, n))
        return 1;
    int best = -1;
    size_t best_len = 0;
    for (unsigned i = 0; i < g_nmounts; ++i)
    {
        size_t l = strlen(g_mounts[i].guest);
        int match = l > best_len && strlen(full) >= l && (full[l] == 0 || full[l] == '\\' || g_mounts[i].guest[l - 1] == '\\');
        for (size_t k = 0; match && k < l; ++k)
            match = lower((unsigned char)full[k]) == lower((unsigned char)g_mounts[i].guest[k]);
        if (match)
            best = (int)i, best_len = l;
    }
    /* the guest's part is code page 1252; a mount's host part is already the host's (UTF-8) */
    char rest[1400];
    if (best < 0 && plat_path_sep != '\\')
        return 0;
    if (!to_utf8(best >= 0 ? full + best_len : full, rest, sizeof rest))
        return 0;
    if (plat_path_sep != '\\')
        for (char* p = rest; *p; ++p)
            if (*p == '\\')
                *p = plat_path_sep;
    /* a Windows host with no mount: the guest path is the host path */
    if ((size_t)snprintf(mapped, sizeof mapped, "%s%s", best >= 0 ? g_mounts[best].host : "", rest) >= sizeof mapped
        || strlen(mapped) + 1 > n)
        return 0;
    strcpy(host, mapped);
    return 1;
}

/* --- a folder's entries --------------------------------------------------------------------------- */
typedef struct
{
    VfsEnt* e;
    int n, cap;
} List;

static void list_add(List* l, const char* name, const char* host)
{
    if (l->n == l->cap)
        l->e = (VfsEnt*)realloc(l->e, (size_t)(l->cap = l->cap ? l->cap * 2 : 64) * sizeof *l->e);
    l->e[l->n].name = dup(name);
    l->e[l->n].host = dup(host);
    l->n++;
}

int vfs_name_cmp(const char* a, const char* b)
{
    const unsigned char *x = (const unsigned char*)a, *y = (const unsigned char*)b;
    for (;; ++x, ++y)
    {
        int cx = *x >= 'a' && *x <= 'z' ? *x - 32 : *x, cy = *y >= 'a' && *y <= 'z' ? *y - 32 : *y;
        if (cx != cy || !cx)
            return cx - cy;
    }
}

static int ent_cmp(const void* a, const void* b) { return vfs_name_cmp(((const VfsEnt*)a)->name, ((const VfsEnt*)b)->name); }

static void list_mount(void* ctx, const char* name, const char* host)
{
    List* l = (List*)ctx;
    for (int i = 0; i < l->n; ++i)
        if (!vfs_name_cmp(l->e[i].name, name))
        {
            free(l->e[i].host);
            l->e[i].host = dup(host);
            return;
        }
    list_add(l, name, host);
}

int vfs_list(const char* guest_dir, VfsEnt** out)
{
    List l = { 0 };
    char host[1400];
    VfDir* d = vfs_host_path(guest_dir, host, sizeof host) ? vf_dir_open(host) : NULL;
    for (const char* e; d && (e = vf_dir_next(d));)
    {
        char gname[300], h[1700];
        vfs_guest_name(e, gname, sizeof gname);
        snprintf(h, sizeof h, "%s%c%s", host, plat_path_sep, e);
        list_add(&l, gname, h);
    }
    int listed = l.n;
    vfs_mounts_in(guest_dir, list_mount, &l);
    if (d)
        vf_dir_close(d);
    else if (l.n == listed)
        return -1;
    qsort(l.e, (size_t)l.n, sizeof *l.e, ent_cmp);
    *out = l.e;
    return l.n;
}

void vfs_list_free(VfsEnt* e, int n)
{
    for (int i = 0; i < n; ++i)
        free(e[i].name), free(e[i].host);
    free(e);
}

const char* vfs_cwd(void)
{
    return g_cwd;
}

int vfs_set_cwd(const char* guest)
{
    char full[512], host[1400];
    PlatStat st;
    if (!vfs_full_path(guest, full, sizeof full) || !vfs_host_path(full, host, sizeof host) || !vf_stat(host, &st) || !st.is_dir)
        return 0;
    strcpy(g_cwd, full);
    return 1;
}
