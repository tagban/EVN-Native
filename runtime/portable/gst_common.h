/* gst_common.h: what music.c and movie_gst.c share on Linux, where GStreamer decodes the game's
 * music and movies (MP3, and QuickTime's .mov with MPEG-4 Part 2). GStreamer isn't linked: it's
 * loaded when first needed (dlopen), so the game runs without it, silent and without movies, and
 * says why in its log. Most desktops have it; the plug-ins it needs are in GStreamer's "good"
 * set (mpg123, qtdemux) and "libav" (the MPEG-4 video).
 *
 * - gst_up: GStreamer loaded and started, once for the process (movie_gst.c).
 * - gst_file: a file GStreamer can open by its path (as mf_common.h's mf_file: a file in a zip,
 *   or spelled in another case, is copied to the temporary folder, removed by gst_file_done).
 * - gst_audio: a file's sound, decoded to 16-bit stereo at a rate, chunk by chunk.
 * - gst_pipeline_start: a pipeline "filesrc name=src ! ... ! appsink name=sink", started and
 *   paused on its first buffer, or its error.
 *
 * Only GStreamer's C functions are called, through pointers; the two structures read directly
 * (GstBuffer's times, GstMapInfo) are part of GStreamer 1.x's fixed ABI. EVN_GST_DIR names a
 * folder to load the libraries from instead (a test on another system). */
#pragma once
#if defined(__linux__) || defined(EVN_GST_TEST)

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "plat.h"
#include "runtime.h"
#include "vfile.h"

/* GstMiniObject and GstBuffer's start, as GStreamer 1.x lays them out */
typedef struct
{
    size_t type;
    int32_t refcount, lockstate;
    uint32_t flags;
    void *copy, *dispose, *free;
    uint32_t priv_uint;
    void* priv_pointer;
} GstMiniObjectX;
typedef struct
{
    GstMiniObjectX mini_object;
    void* pool;
    uint64_t pts, dts, duration, offset, offset_end;
} GstBufferX;
/* GstMapInfo, with room to spare */
typedef struct
{
    void* memory;
    int flags;
    uint8_t* data;
    size_t size, maxsize;
    void* user_data[4];
    void* reserved[4];
    void* spare[8];
} GstMapInfoX;
typedef struct
{
    uint32_t domain;
    int code;
    char* message;
} GErrorX;

#define GSTX_STATE_NULL 1
#define GSTX_STATE_PAUSED 3
#define GSTX_STATE_PLAYING 4
#define GSTX_CHANGE_FAILURE 0
#define GSTX_FORMAT_TIME 3
#define GSTX_SEEK_FLUSH 1
#define GSTX_SEEK_KEY_UNIT 4
#define GSTX_MAP_READ 1
#define GSTX_MESSAGE_ERROR 2
#define GSTX_SECOND 1000000000ull
#define GSTX_NONE 0xFFFFFFFFFFFFFFFFull

typedef struct
{
    int (*init_check)(int*, char***, void**);
    void* (*parse_launch)(const char*, void**);
    void* (*bin_get_by_name)(void*, const char*);
    int (*element_set_state)(void*, int);
    int (*element_get_state)(void*, int*, int*, uint64_t);
    int (*element_query_duration)(void*, int, int64_t*);
    int (*element_seek_simple)(void*, int, int, int64_t);
    void* (*element_get_bus)(void*);
    void* (*bus_timed_pop_filtered)(void*, uint64_t, int);
    void (*message_parse_error)(void*, GErrorX**, char**);
    void (*object_unref)(void*);
    void (*mini_object_unref)(void*);
    void* (*sample_get_buffer)(void*);
    void* (*sample_get_caps)(void*);
    void* (*caps_get_structure)(void*, unsigned);
    int (*structure_get_int)(void*, const char*, int*);
    int (*buffer_map)(void*, GstMapInfoX*, int);
    void (*buffer_unmap)(void*, GstMapInfoX*);
    void* (*app_sink_try_pull_sample)(void*, uint64_t);
    void* (*app_sink_try_pull_preroll)(void*, uint64_t);
    int (*app_sink_is_eos)(void*);
    void (*object_set)(void*, const char*, ...);
    void (*error_free)(GErrorX*);
    void (*free)(void*);
} GstApi;

/* GStreamer's functions, loaded (movie_gst.c, for the process) */
extern GstApi g_gst;

/* GStreamer loaded and started: 1; else 0, with why (once) in the log */
int gst_up(void);

typedef struct
{
    char path[1024]; /* the path GStreamer opens */
    int temporary;   /* a copy, removed at the end */
} GstFile;

static inline int gst_file(const char* path, GstFile* f)
{
    memset(f, 0, sizeof *f);
    PlatStat st;
    if (plat_stat(path, &st) && !st.is_dir)
    {
        snprintf(f->path, sizeof f->path, "%s", path);
        return 1;
    }
    size_t n = 0;
    unsigned char* d = vf_load(path, &n);
    if (!d)
        return 0;
    static volatile uint32_t serial;
    const char* tmp = getenv("TMPDIR");
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(f->path, sizeof f->path, "%s/evn-media-%d-%u-%s", tmp && *tmp ? tmp : "/tmp", (int)getpid(),
        (unsigned)plat_atomic_add32(&serial, 1), base);
    FILE* o = fopen(f->path, "wb");
    int ok = o && fwrite(d, 1, n, o) == n;
    if (o && fclose(o))
        ok = 0;
    free(d);
    if (!ok)
    {
        remove(f->path);
        return 0;
    }
    f->temporary = 1;
    return 1;
}

static inline void gst_file_done(GstFile* f)
{
    if (f->temporary)
        remove(f->path);
    f->temporary = 0;
}

/* the pipeline's first error, into why; 1 if there was one */
static inline int gst_error(void* pipeline, char* why, size_t n)
{
    void* bus = g_gst.element_get_bus(pipeline);
    void* msg = bus ? g_gst.bus_timed_pop_filtered(bus, 0, GSTX_MESSAGE_ERROR) : NULL;
    if (msg)
    {
        GErrorX* e = NULL;
        char* dbg = NULL;
        g_gst.message_parse_error(msg, &e, &dbg);
        snprintf(why, n, "%s", e && e->message ? e->message : "an error");
        if (e)
            g_gst.error_free(e);
        if (dbg)
            g_gst.free(dbg);
        g_gst.mini_object_unref(msg);
    }
    if (bus)
        g_gst.object_unref(bus);
    return msg != NULL;
}

/* "filesrc name=src ! <middle> ! appsink name=sink ..." on path, paused on its first buffer: the
 * pipeline, and its sink in *sink; NULL, and why, if it can't play the file */
static inline void* gst_pipeline_start(const char* desc, const char* path, void** sink, char* why, size_t n)
{
    void* err = NULL;
    void* p = g_gst.parse_launch(desc, &err);
    if (!p)
    {
        snprintf(why, n, "%s", err ? ((GErrorX*)err)->message : "no pipeline");
        if (err)
            g_gst.error_free((GErrorX*)err);
        return NULL;
    }
    if (err) /* made, with a warning (an element missing) */
        g_gst.error_free((GErrorX*)err);
    void* src = g_gst.bin_get_by_name(p, "src");
    *sink = g_gst.bin_get_by_name(p, "sink");
    if (!src || !*sink)
    {
        snprintf(why, n, "a GStreamer element is missing");
        goto fail;
    }
    g_gst.object_set(src, "location", path, (char*)NULL);
    g_gst.object_unref(src), src = NULL;
    g_gst.element_set_state(p, GSTX_STATE_PAUSED);
    if (g_gst.element_get_state(p, NULL, NULL, 10 * GSTX_SECOND) == GSTX_CHANGE_FAILURE)
    {
        if (!gst_error(p, why, n))
            snprintf(why, n, "it can't be decoded here");
        goto fail;
    }
    return p;
fail:
    if (src)
        g_gst.object_unref(src);
    if (*sink)
        g_gst.object_unref(*sink), *sink = NULL;
    g_gst.element_set_state(p, GSTX_STATE_NULL);
    g_gst.object_unref(p);
    return NULL;
}

static inline void gst_pipeline_stop(void* p, void* sink)
{
    if (sink)
        g_gst.object_unref(sink);
    if (p)
    {
        g_gst.element_set_state(p, GSTX_STATE_NULL);
        g_gst.object_unref(p);
    }
}

/* path's sound as 16-bit stereo at rate, handed to fn chunk by chunk (it returns 0 to stop);
 * 1 when it was read to the end (or stopped), else 0 and why */
static inline int gst_audio(const char* path, int rate, int (*fn)(void* ctx, const int16_t* pcm, size_t frames),
    void* ctx, volatile int* quit, char* why, size_t n)
{
    if (!gst_up())
    {
        snprintf(why, n, "GStreamer isn't here");
        return 0;
    }
    GstFile file;
    if (!gst_file(path, &file))
    {
        snprintf(why, n, "can't be read");
        return 0;
    }
    char desc[400];
    snprintf(desc, sizeof desc,
        "filesrc name=src ! decodebin ! audioconvert ! audioresample ! "
        "audio/x-raw,format=S16LE,layout=interleaved,channels=2,rate=%d ! appsink name=sink sync=false max-buffers=16",
        rate);
    void* sink = NULL;
    void* p = gst_pipeline_start(desc, file.path, &sink, why, n);
    int ok = p != NULL;
    if (p)
        g_gst.element_set_state(p, GSTX_STATE_PLAYING);
    while (ok && !(quit && *quit))
    {
        void* s = g_gst.app_sink_try_pull_sample(sink, GSTX_SECOND);
        if (!s)
        {
            if (g_gst.app_sink_is_eos(sink))
                break;
            if (gst_error(p, why, n))
                ok = 0;
            continue; /* not yet: a second passed */
        }
        void* b = g_gst.sample_get_buffer(s);
        GstMapInfoX map;
        memset(&map, 0, sizeof map);
        int more = 1;
        if (b && g_gst.buffer_map(b, &map, GSTX_MAP_READ))
        {
            more = fn(ctx, (const int16_t*)map.data, map.size / 4);
            g_gst.buffer_unmap(b, &map);
        }
        g_gst.mini_object_unref(s);
        if (!more)
            break;
    }
    gst_pipeline_stop(p, sink);
    gst_file_done(&file);
    return ok;
}

#endif
