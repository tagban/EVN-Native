/* mf_common.h: what music.c and movie_win.c share on Windows, where Media Foundation decodes the
 * game's music and movies (MP3, and QuickTime's .mov with MPEG-4 Part 2: codecs Windows has).
 *
 * - mf_start: Media Foundation started once for the process, and COM on the calling thread (each
 *   thread that reads calls it; a thread COM already knows keeps its apartment).
 * - mf_file: a file Media Foundation can open by its path: the file itself when it's on the disk
 *   as written, else (a file in a zip, or spelled in another case) a copy in the temporary folder,
 *   removed by mf_file_done.
 *
 * The GUIDs are defined here (initguid.h; selectany, so two files defining them is fine): mingw's
 * mfuuid isn't needed. Link with mfplat, mfreadwrite and ole32. */
#pragma once
#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS /* IMFSourceReader_ReadSample(r, ...) and the like, for C */
#endif
#include <initguid.h>
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "vfile.h"

typedef struct
{
    wchar_t wide[1024]; /* the path Media Foundation opens */
    int temporary;      /* a copy, removed at the end */
} MfFile;

static inline int mf_start(void)
{
    static volatile LONG started; /* 1 started, -1 couldn't */
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (!started)
    {
        LONG s = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET)) ? 1 : -1;
        InterlockedCompareExchange(&started, s, 0);
    }
    return started > 0;
}

/* Media Foundation stays started until the process ends (it's started once) */
static inline void mf_stop(void) {}

static inline int mf_file(const char* path, MfFile* f)
{
    memset(f, 0, sizeof *f);
    PlatStat st;
    if (plat_stat(path, &st) && !st.is_dir)
        return MultiByteToWideChar(CP_UTF8, 0, path, -1, f->wide, (int)(sizeof f->wide / sizeof f->wide[0])) > 0;
    size_t n = 0;
    unsigned char* d = vf_load(path, &n);
    if (!d)
        return 0;
    wchar_t dir[MAX_PATH + 1];
    DWORD k = GetTempPathW(MAX_PATH + 1, dir);
    const char* base = strrchr(path, '/');
    const char* base2 = strrchr(path, '\\');
    if (!base || (base2 && base2 > base))
        base = base2;
    base = base ? base + 1 : path;
    wchar_t wbase[260];
    if (!k || !MultiByteToWideChar(CP_UTF8, 0, base, -1, wbase, 260))
    {
        free(d);
        return 0;
    }
    _snwprintf(f->wide, sizeof f->wide / sizeof f->wide[0] - 1, L"%lsevn-media-%lu-%ls", dir,
        (unsigned long)GetCurrentProcessId(), wbase);
    HANDLE h = CreateFileW(f->wide, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    DWORD wrote = 0;
    BOOL ok = h != INVALID_HANDLE_VALUE && WriteFile(h, d, (DWORD)n, &wrote, NULL) && wrote == n;
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    free(d);
    if (!ok)
    {
        DeleteFileW(f->wide);
        return 0;
    }
    f->temporary = 1;
    return 1;
}

static inline void mf_file_done(MfFile* f)
{
    if (f->temporary)
        DeleteFileW(f->wide);
    f->temporary = 0;
}

#endif
