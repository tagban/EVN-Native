/* mf_common.h: what music.c and movie_win.c share on Windows, where Media Foundation decodes the
 * game's music and movies (MP3, and QuickTime's .mov with MPEG-4 Part 2: codecs Windows has).
 *
 * - mf_start: Media Foundation loaded and started once for the process, and COM on the calling
 *   thread (each thread that reads calls it; a thread COM already knows keeps its apartment).
 *   Its few functions are looked up then (mfplat, mfreadwrite, ole32), not linked: zig on Windows
 *   doesn't find their import libraries, and a Windows without Media Foundation (the "N"
 *   editions, before their Media Feature Pack) still runs the game, without music and movies.
 * - mf_file: a file Media Foundation can open by its path: the file itself when it's on the disk
 *   as written, else (a file in a zip, or spelled in another case) a copy in the temporary folder,
 *   removed by mf_file_done.
 *
 * The GUIDs are defined here (initguid.h; selectany, so two files defining them is fine): mingw's
 * mfuuid isn't needed, and nothing else is linked. */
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "runtime.h"
#include "vfile.h"

typedef struct
{
    wchar_t wide[1024]; /* the path Media Foundation opens */
    int temporary;      /* a copy, removed at the end */
} MfFile;

/* the functions used, found in their DLLs by mf_start; the calls below go through them */
static struct
{
    HRESULT(WINAPI* startup)(ULONG, DWORD);
    HRESULT(WINAPI* create_attributes)(IMFAttributes**, UINT32);
    HRESULT(WINAPI* create_media_type)(IMFMediaType**);
    HRESULT(WINAPI* create_reader_url)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
    HRESULT(WINAPI* co_initialize_ex)(LPVOID, DWORD);
    HRESULT(WINAPI* prop_variant_clear)(PROPVARIANT*);
} g_mf;
#define MFStartup g_mf.startup
#define MFCreateAttributes g_mf.create_attributes
#define MFCreateMediaType g_mf.create_media_type
#define MFCreateSourceReaderFromURL g_mf.create_reader_url
#define CoInitializeEx g_mf.co_initialize_ex
#define PropVariantClear g_mf.prop_variant_clear

static inline void* mf_fn(HMODULE m, const char* name) { return m ? (void*)GetProcAddress(m, name) : NULL; }

static inline int mf_start(void)
{
    static volatile LONG started; /* 1 started, -1 couldn't */
    if (!InterlockedCompareExchange(&started, 0, 0))
    {
        HMODULE plat = LoadLibraryW(L"mfplat.dll"), rw = LoadLibraryW(L"mfreadwrite.dll"), ole = LoadLibraryW(L"ole32.dll");
        *(void**)&g_mf.startup = mf_fn(plat, "MFStartup");
        *(void**)&g_mf.create_attributes = mf_fn(plat, "MFCreateAttributes");
        *(void**)&g_mf.create_media_type = mf_fn(plat, "MFCreateMediaType");
        *(void**)&g_mf.create_reader_url = mf_fn(rw, "MFCreateSourceReaderFromURL");
        *(void**)&g_mf.co_initialize_ex = mf_fn(ole, "CoInitializeEx");
        *(void**)&g_mf.prop_variant_clear = mf_fn(ole, "PropVariantClear");
        LONG s = -1;
        if (g_mf.startup && g_mf.create_attributes && g_mf.create_media_type && g_mf.create_reader_url &&
            g_mf.co_initialize_ex && g_mf.prop_variant_clear)
        {
            g_mf.co_initialize_ex(NULL, COINIT_MULTITHREADED);
            s = SUCCEEDED(g_mf.startup(MF_VERSION, MFSTARTUP_NOSOCKET)) ? 1 : -1;
        }
        else
            rt_log("[mf] Media Foundation isn't on this Windows: no music or movies\n");
        InterlockedCompareExchange(&started, s, 0);
    }
    if (InterlockedCompareExchange(&started, 0, 0) <= 0)
        return 0;
    g_mf.co_initialize_ex(NULL, COINIT_MULTITHREADED); /* this thread's COM */
    return 1;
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
