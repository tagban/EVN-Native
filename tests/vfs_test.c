/* Checks vfs.c: guest paths to host paths through the mount table, and the mount points a folder's
 * listing shows (an edition's plug-ins); and vfile.c: a zip read in place as a folder.
 *
 *   python3 tools/build.py vfs-test
 *
 * build.py writes the zip it reads (build/vfs_test_files/Test.zip) and the same files unzipped
 * beside it, with Python's zipfile.
 *
 * With a second folder, on a disk that tells cases apart (a case-sensitive disk image on a Mac:
 * EVN_CS_DIR=/Volumes/X/t python3 tools/build.py vfs-test), names are checked in any case there. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "vfile.h"
#include "vfs.h"

static int g_fail;

static void expect_host(const char* guest, const char* want)
{
    char host[1400];
    int ok = vfs_host_path(guest, host, sizeof host);
    if (want ? !ok || strcmp(host, want) : ok)
    {
        printf("FAIL %s -> %s (wanted %s)\n", guest, ok ? host : "(nothing)", want ? want : "(nothing)");
        g_fail = 1;
    }
}

static char g_seen[2048];
static void seen(void* ctx, const char* name, const char* host)
{
    (void)ctx;
    size_t l = strlen(g_seen);
    snprintf(g_seen + l, sizeof g_seen - l, "%s%s=%s", l ? ";" : "", name, host);
}

static void expect_in(const char* dir, const char* want)
{
    g_seen[0] = 0;
    vfs_mounts_in(dir, seen, NULL);
    if (strcmp(g_seen, want))
    {
        printf("FAIL in %s: %s (wanted %s)\n", dir, g_seen, want);
        g_fail = 1;
    }
}

static void fail(const char* what, const char* detail)
{
    printf("FAIL %s: %s\n", what, detail);
    g_fail = 1;
}

static void expect_dir(const char* host, const char* want)
{
    char got[1024] = "";
    VfDir* d = vf_dir_open(host);
    for (const char* e; d && (e = vf_dir_next(d));)
        snprintf(got + strlen(got), sizeof got - strlen(got), "%s%s", got[0] ? ";" : "", e);
    vf_dir_close(d);
    if (!d || strcmp(got, want))
        fail(host, d ? got : "(no folder)");
}

static void expect_list(const char* guest, const char* want)
{
    char got[2048] = "";
    VfsEnt* e;
    int n = vfs_list(guest, &e);
    for (int i = 0; i < n; ++i)
        snprintf(got + strlen(got), sizeof got - strlen(got), "%s%s", got[0] ? ";" : "", e[i].name);
    if (n >= 0)
        vfs_list_free(e, n);
    if (n < 0 || strcmp(got, want))
        fail(guest, n < 0 ? "(no folder)" : got);
}

/* a member, read whole, is the file it was made from */
static void expect_same(const char* dir, const char* name)
{
    char z[1024], p[1024];
    snprintf(z, sizeof z, "%s/Test.zip/%s", dir, name);
    snprintf(p, sizeof p, "%s/plain/%s", dir, name);
    size_t zn = 0, pn = 0;
    unsigned char *zd = vf_load(z, &zn), *pd = plat_read_file(p, &pn);
    PlatStat st;
    if (!zd || !pd || zn != pn || memcmp(zd, pd, zn))
        fail(name, zd ? "differs" : "unreadable");
    else if (!vf_stat(z, &st) || st.is_dir || st.size != zn || !st.readonly)
        fail(name, "stat");
    free(zd);
    free(pd);
}

static void zips(const char* dir)
{
    char p[1024];
    PlatStat st;
    snprintf(p, sizeof p, "%s/Test.zip", dir);
    if (!vf_stat(p, &st) || !st.is_dir)
        fail("Test.zip", "not a folder");
    snprintf(p, sizeof p, "%s/NotAZip.zip", dir);
    if (!vf_stat(p, &st) || st.is_dir)
        fail("NotAZip.zip", "not a file");
    snprintf(p, sizeof p, "%s/Test.zip", dir);
    expect_dir(p, "a.txt;big.txt;Caf\xc3\xa9;empty.txt;Plug;rand.bin;stored.txt");
    snprintf(p, sizeof p, "%s/Test.zip/Plug", dir);
    expect_dir(p, "Inner");
    snprintf(p, sizeof p, "%s/Test.zip/plug/INNER/", dir); /* any case, as on Windows */
    expect_dir(p, "x.rez");
    static const char* const NAMES[] = { "a.txt", "big.txt", "rand.bin", "empty.txt", "stored.txt", "Plug/Inner/x.rez" };
    for (int r = 0; r < 2; ++r) /* the second time from the members kept */
        for (unsigned i = 0; i < sizeof NAMES / sizeof *NAMES; ++i)
            expect_same(dir, NAMES[i]);

    snprintf(p, sizeof p, "%s/Test.zip/Plug/Inner/x.rez", dir);
    VfFile* f = vf_open(p, PLAT_READ);
    unsigned char b[5];
    if (!f || vf_size(f) != 4 + 256 * 40 || vf_seek(f, 4 + 300, 0) != 304 || vf_read(f, b, 5) != 5 || b[0] != 44 || b[4] != 48
        || vf_seek(f, -2, 2) != 4 + 256 * 40 - 2 || vf_read(f, b, 5) != 2 || vf_read(f, b, 5) != 0)
        fail("x.rez", "seek and read");
    vf_close(f);
    if (vf_open(p, PLAT_READ | PLAT_WRITE) || vf_error() != PLAT_ACCESS)
        fail("x.rez", "opened to write");
    snprintf(p, sizeof p, "%s/Test.zip/Plug/._x.rez", dir);
    if (vf_stat(p, &st))
        fail("._x.rez", "listed");
    snprintf(p, sizeof p, "%s/Test.zip/nope.txt", dir);
    if (vf_stat(p, &st) || vf_error() != PLAT_NOT_FOUND)
        fail("nope.txt", "found");

    /* through the guest's paths: a zip mounted as a plug-in, and a folder holding one */
    vfs_mount("C:\\Files", dir);
    snprintf(p, sizeof p, "%s/Test.zip", dir);
    vfs_mount_entry("C:\\TC\\Nova Plug-ins", "Test.zip", p);
    expect_list("C:\\Files\\Test.zip\\Plug\\Inner", "x.rez");
    expect_list("C:\\TC\\Nova Plug-ins", "Ares.rez;Caf\xe9 Data;Test.zip");
    expect_list("C:\\TC\\Nova Plug-ins\\Test.zip\\plug", "Inner");
    expect_list("C:\\TC\\Nova Plug-ins\\Test.zip\\Caf\xe9", "n.txt");
}

static void write_file(const char* path, const char* text)
{
    PlatFile* f = plat_file_open(path, PLAT_WRITE | PLAT_CREATE | PLAT_TRUNCATE);
    if (!f || plat_file_write(f, text, (uint32_t)strlen(text)) != (int64_t)strlen(text))
        fail(path, "can't write the fixture");
    if (f)
        plat_file_close(f);
}

/* names in any case, as on Windows, on a disk that tells cases apart; zip is build.py's Test.zip */
static void cases(const char* dir, const char* zip)
{
    char p[1024], q[1024];
    PlatStat st;
    snprintf(p, sizeof p, "%s/Lower", dir);
    snprintf(q, sizeof q, "%s/lower", dir);
    if (!plat_mkdir(p) && plat_error() != PLAT_EXISTS)
        fail(dir, "can't make folders here");
    if (plat_stat(q, &st))
    {
        puts("(no case test: that disk ignores case)");
        return;
    }
    snprintf(p, sizeof p, "%s/Nova Files", dir);
    plat_mkdir(p);
    snprintf(p, sizeof p, "%s/Nova Files/Nova Data 1.rez", dir);
    write_file(p, "data one");
    snprintf(p, sizeof p, "%s/Plug-Ins", dir);
    plat_mkdir(p);
    snprintf(p, sizeof p, "%s/Plug-Ins/Thing.ZIP", dir);
    size_t zn = 0;
    unsigned char* zd = plat_read_file(zip, &zn);
    PlatFile* f = zd ? plat_file_open(p, PLAT_WRITE | PLAT_CREATE | PLAT_TRUNCATE) : NULL;
    if (!f || plat_file_write(f, zd, (uint32_t)zn) != (int64_t)zn)
        fail(p, "can't copy the zip");
    if (f)
        plat_file_close(f);
    free(zd);

    snprintf(p, sizeof p, "%s/nova files/NOVA DATA 1.REZ", dir);
    size_t n = 0;
    unsigned char* d = vf_load(p, &n);
    if (!d || n != 8 || memcmp(d, "data one", 8))
        fail(p, "not read");
    free(d);
    if (!vf_stat(p, &st) || st.is_dir || st.size != 8)
        fail(p, "stat");
    snprintf(p, sizeof p, "%s/NOVA FILES", dir);
    expect_dir(p, "Nova Data 1.rez");
    snprintf(p, sizeof p, "%s/plug-ins/thing.zip/plug/inner/X.REZ", dir); /* the zip's own name too */
    if (!vf_stat(p, &st) || st.size != 4 + 256 * 40)
        fail(p, "stat through the zip");
    snprintf(p, sizeof p, "%s/nova files/nope.rez", dir);
    if (vf_stat(p, &st) || vf_error() != PLAT_NOT_FOUND)
        fail(p, "a missing file in a folder that's there: not PLAT_NOT_FOUND");
    snprintf(p, sizeof p, "%s/no files/nope.rez", dir);
    if (vf_stat(p, &st) || vf_error() != PLAT_PATH_NOT_FOUND)
        fail(p, "a missing folder: not PLAT_PATH_NOT_FOUND");

    /* making files: in the folder that's there, and the file that's there in another case */
    snprintf(p, sizeof p, "%s/nova files/Pilot.plt", dir);
    VfFile* v = vf_open(p, PLAT_WRITE | PLAT_CREATE | PLAT_TRUNCATE);
    if (!v || vf_write(v, "abc", 3) != 3)
        fail(p, "not made");
    vf_close(v);
    snprintf(p, sizeof p, "%s/NOVA FILES/PILOT.PLT", dir);
    v = vf_open(p, PLAT_WRITE | PLAT_CREATE | PLAT_TRUNCATE);
    if (!v || vf_write(v, "abcd", 4) != 4)
        fail(p, "not opened");
    vf_close(v);
    snprintf(p, sizeof p, "%s/Nova Files", dir);
    expect_dir(p, "Nova Data 1.rez;Pilot.plt");
    snprintf(p, sizeof p, "%s/Nova Files/Pilot.plt", dir);
    if (!plat_stat(p, &st) || st.size != 4)
        fail(p, "not the file written");
    snprintf(p, sizeof p, "%s/NOVA FILES/pilot.PLT", dir);
    if (vf_open(p, PLAT_WRITE | PLAT_CREATE | PLAT_EXCL))
        fail(p, "made again, with PLAT_EXCL");

    /* vf_spell, for the plat_* calls */
    snprintf(p, sizeof p, "%s/nova files/Sub", dir);
    snprintf(q, sizeof q, "%s/Nova Files/Sub", dir);
    if (!vf_spell(p, sizeof p, 1) || strcmp(p, q))
        fail(p, "spelled");
    snprintf(p, sizeof p, "%s/nova files/Sub", dir);
    if (vf_spell(p, sizeof p, 0))
        fail(p, "spelled, though missing");
    snprintf(p, sizeof p, "%s/Nova Files/Nova Data 1.rez", dir);
    if (vf_spell(p, sizeof p, 0))
        fail(p, "spelled, though there as written");

    snprintf(p, sizeof p, "%s/Nova Files/Pilot.plt", dir);
    plat_unlink(p);
}

int main(int argc, char** argv)
{
    vfs_init("C:\\");
    vfs_mount("C:\\EV Nova", "/game");
    vfs_mount("C:\\TC", "/home/Th\xc3\xa9o/tc"); /* a host path that isn't ASCII: kept as it is */
    vfs_mount("C:\\TC\\Nova Plug-ins", "/ed/.loaded");
    vfs_mount("C:\\TC\\Pilots", "/ed/Pilots");
    vfs_mount_entry("C:\\TC\\Nova Plug-ins", "Ares.rez", "/ed/Plugins/Ares.rez");
    vfs_mount_entry("C:\\TC\\Nova Plug-ins", "Caf\xc3\xa9 Data", "/tc/Plug-ins/Caf\xc3\xa9 Data");
    /* more mounts than the old fixed table held */
    for (int i = 0; i < 40; ++i)
    {
        char g[64], h[64];
        snprintf(g, sizeof g, "C:\\many\\p%02d", i);
        snprintf(h, sizeof h, "/many/%02d", i);
        vfs_mount(g, h);
    }

    expect_host("C:\\EV Nova\\Nova Files\\Nova Data 1.ndat", "/game/Nova Files/Nova Data 1.ndat");
    expect_host("c:/ev nova/x", "/game/x");
    expect_host("C:\\TC", "/home/Th\xc3\xa9o/tc");
    expect_host("C:\\TC\\Nova Files\\a.ndat", "/home/Th\xc3\xa9o/tc/Nova Files/a.ndat");
    expect_host("C:\\TC\\Nova Plug-ins", "/ed/.loaded");
    expect_host("C:\\TC\\Nova Plug-ins\\Ares.rez", "/ed/Plugins/Ares.rez");
    expect_host("C:\\TC\\nova plug-ins\\ARES.REZ", "/ed/Plugins/Ares.rez");
    expect_host("C:\\TC\\Nova Plug-ins\\Ares.rezz", "/ed/.loaded/Ares.rezz");
    expect_host("C:\\TC\\Nova Plug-ins\\Caf\xe9 Data\\x.rez", "/tc/Plug-ins/Caf\xc3\xa9 Data/x.rez"); /* 1252 in, UTF-8 out */
    expect_host("C:\\TC\\Nova Plug-ins\\Other.rez", "/ed/.loaded/Other.rez");
    expect_host("C:\\many\\p39\\f", "/many/39/f");
    expect_host("D:\\nowhere", NULL);

    expect_in("C:\\TC\\Nova Plug-ins", "Ares.rez=/ed/Plugins/Ares.rez;Caf\xe9 Data=/tc/Plug-ins/Caf\xc3\xa9 Data");
    expect_in("c:\\tc\\nova plug-ins\\", "Ares.rez=/ed/Plugins/Ares.rez;Caf\xe9 Data=/tc/Plug-ins/Caf\xc3\xa9 Data");
    expect_in("C:\\TC", "Nova Plug-ins=/ed/.loaded;Pilots=/ed/Pilots");
    expect_in("C:\\", "EV Nova=/game;TC=/home/Th\xc3\xa9o/tc");
    expect_in("C:\\T", "");

    char name[64];
    vfs_guest_name("Caf\xc3\xa9 \xe2\x84\xa2", name, sizeof name); /* é is in 1252; ™ is 0x99 there but not yet */
    if (strcmp(name, "Caf\xe9 ?"))
    {
        printf("FAIL guest name: %s\n", name);
        g_fail = 1;
    }

    if (argc > 1)
        zips(argv[1]);
    else
        puts("(no zip test: no folder given)");
    if (argc > 2)
    {
        char zip[1024];
        snprintf(zip, sizeof zip, "%s/Test.zip", argv[1]);
        cases(argv[2], zip);
    }

    puts(g_fail ? "vfs: FAILED" : "vfs: all good");
    return g_fail;
}
