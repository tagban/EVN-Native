/* movie.h on Linux: GStreamer (gst_common.h, loaded when first needed) decodes the movie and hands
 * out frames as BGRx through an appsink, which keeps two frames at most, so the decoder runs only
 * as far ahead as the game asks. A movie inside a zip is copied to the temporary folder first, as
 * movie_win.c does. Without GStreamer, or its MPEG-4 decoder (GStreamer's libav plug-ins), no
 * movie opens and the game goes on without it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dlfcn.h>

#include "gst_common.h"
#include "movie.h"
#include "runtime.h"

/* --- GStreamer, loaded once for the process (gst_common.h) ------------------------------------ */
GstApi g_gst;

static void* gst_open_lib(const char* linux_name, const char* mac_name)
{
    const char* dir = getenv("EVN_GST_DIR");
    if (dir && *dir)
    {
        char p[1024];
#ifdef __APPLE__
        snprintf(p, sizeof p, "%s/%s", dir, mac_name);
#else
        snprintf(p, sizeof p, "%s/%s", dir, linux_name);
#endif
        return dlopen(p, RTLD_NOW | RTLD_LOCAL);
    }
    (void)mac_name;
    return dlopen(linux_name, RTLD_NOW | RTLD_LOCAL);
}

/* GStreamer loaded and started: 1; else 0, with why (once) in the log */
int gst_up(void)
{
    static volatile uint32_t state; /* 0 not tried, 1 trying, 2 up, 3 not here */
    uint32_t s = plat_atomic_add32(&state, 0);
    while (s == 1)
    {
        plat_sleep_ms(1);
        s = plat_atomic_add32(&state, 0);
    }
    if (s >= 2)
        return s == 2;
    if (plat_atomic_cas32(&state, 0, 1) != 0)
        return gst_up();
    void* core = gst_open_lib("libgstreamer-1.0.so.0", "libgstreamer-1.0.0.dylib");
    void* app = gst_open_lib("libgstapp-1.0.so.0", "libgstapp-1.0.0.dylib");
    void* gobj = gst_open_lib("libgobject-2.0.so.0", "libgobject-2.0.0.dylib");
    void* glib = gst_open_lib("libglib-2.0.so.0", "libglib-2.0.0.dylib");
    int ok = core && app && gobj && glib;
#define GSTX_SYM(lib, field, name) \
    if (ok && !(*(void**)&g_gst.field = dlsym(lib, name))) \
        ok = 0, rt_log("[gst] no %s\n", name);
    GSTX_SYM(core, init_check, "gst_init_check")
    GSTX_SYM(core, parse_launch, "gst_parse_launch")
    GSTX_SYM(core, bin_get_by_name, "gst_bin_get_by_name")
    GSTX_SYM(core, element_set_state, "gst_element_set_state")
    GSTX_SYM(core, element_get_state, "gst_element_get_state")
    GSTX_SYM(core, element_query_duration, "gst_element_query_duration")
    GSTX_SYM(core, element_seek_simple, "gst_element_seek_simple")
    GSTX_SYM(core, element_get_bus, "gst_element_get_bus")
    GSTX_SYM(core, bus_timed_pop_filtered, "gst_bus_timed_pop_filtered")
    GSTX_SYM(core, message_parse_error, "gst_message_parse_error")
    GSTX_SYM(core, object_unref, "gst_object_unref")
    GSTX_SYM(core, mini_object_unref, "gst_mini_object_unref")
    GSTX_SYM(core, sample_get_buffer, "gst_sample_get_buffer")
    GSTX_SYM(core, sample_get_caps, "gst_sample_get_caps")
    GSTX_SYM(core, caps_get_structure, "gst_caps_get_structure")
    GSTX_SYM(core, structure_get_int, "gst_structure_get_int")
    GSTX_SYM(core, buffer_map, "gst_buffer_map")
    GSTX_SYM(core, buffer_unmap, "gst_buffer_unmap")
    GSTX_SYM(app, app_sink_try_pull_sample, "gst_app_sink_try_pull_sample")
    GSTX_SYM(app, app_sink_try_pull_preroll, "gst_app_sink_try_pull_preroll")
    GSTX_SYM(app, app_sink_is_eos, "gst_app_sink_is_eos")
    GSTX_SYM(gobj, object_set, "g_object_set")
    GSTX_SYM(glib, error_free, "g_error_free")
    GSTX_SYM(glib, free, "g_free")
#undef GSTX_SYM
    if (ok && !g_gst.init_check(NULL, NULL, NULL))
        ok = 0, rt_log("[gst] GStreamer didn't start\n");
    if (!core || !app || !gobj || !glib)
        rt_log("[gst] GStreamer 1.0 isn't installed (%s): no music or movies\n", dlerror());
    plat_atomic_cas32(&state, 1, ok ? 2 : 3);
    return ok;
}

/* --- the movies ----------------------------------------------------------------------------------- */
struct MovieDec
{
    void* pipe;
    void* sink;
    void* next;          /* a sample read, not shown yet */
    double next_t;       /* its time, s */
    int w, h;
    uint32_t* frame;     /* the last frame handed out, 0x00RRGGBB */
    double frame_t;      /* its time */
    int have, ended;
    GstFile file;        /* the file, or a copy of a movie in a zip */
};

MovieDec* moviedec_open(const char* path, int* w, int* h, double* seconds)
{
    char why[300] = "GStreamer isn't here";
    MovieDec* m = (MovieDec*)calloc(1, sizeof *m);
    if (!m)
        return NULL;
    if (!gst_up())
        goto fail;
    if (!gst_file(path, &m->file))
    {
        snprintf(why, sizeof why, "can't be read");
        goto fail;
    }
    m->pipe = gst_pipeline_start("filesrc name=src ! decodebin ! videoconvert ! video/x-raw,format=BGRx ! "
                                 "appsink name=sink sync=false max-buffers=2",
        m->file.path, &m->sink, why, sizeof why);
    if (!m->pipe)
        goto fail;
    /* its size, from the first frame (which comes again once it plays) */
    void* first = g_gst.app_sink_try_pull_preroll(m->sink, 5 * GSTX_SECOND);
    void* caps = first ? g_gst.sample_get_caps(first) : NULL;
    void* st = caps ? g_gst.caps_get_structure(caps, 0) : NULL;
    if (!st || !g_gst.structure_get_int(st, "width", &m->w) || !g_gst.structure_get_int(st, "height", &m->h))
        m->w = m->h = 0;
    if (first)
        g_gst.mini_object_unref(first);
    if (m->w <= 0 || m->h <= 0 || !(m->frame = (uint32_t*)calloc((size_t)m->w * (size_t)m->h, 4)))
    {
        snprintf(why, sizeof why, "no pictures");
        goto fail;
    }
    int64_t dur = 0;
    if (g_gst.element_query_duration(m->pipe, GSTX_FORMAT_TIME, &dur) && dur > 0)
        *seconds = (double)dur / 1e9;
    g_gst.element_set_state(m->pipe, GSTX_STATE_PLAYING);
    *w = m->w, *h = m->h;
    return m;
fail:
    rt_log("[movie] %s: %s\n", path, why);
    moviedec_close(m);
    return NULL;
}

/* a decoded frame into m->frame */
static int take(MovieDec* m, void* sample)
{
    void* b = g_gst.sample_get_buffer(sample);
    GstMapInfoX map;
    memset(&map, 0, sizeof map);
    if (!b || !g_gst.buffer_map(b, &map, GSTX_MAP_READ))
        return 0;
    size_t stride = (size_t)m->w * 4; /* BGRx: rows of whole pixels, so no padding */
    int ok = map.size >= stride * (size_t)m->h;
    for (int y = 0; ok && y < m->h; ++y)
    {
        const uint32_t* src = (const uint32_t*)(map.data + stride * (size_t)y); /* B, G, R, x: 0xXXRRGGBB */
        uint32_t* d = m->frame + (size_t)y * (size_t)m->w;
        for (int x = 0; x < m->w; ++x)
            d[x] = src[x] & 0xFFFFFFu;
    }
    g_gst.buffer_unmap(b, &map);
    return ok;
}

/* from the start again (an earlier time: a movie that loops) */
static int rewind_movie(MovieDec* m)
{
    if (m->next)
        g_gst.mini_object_unref(m->next), m->next = NULL;
    m->have = m->ended = 0;
    return g_gst.element_seek_simple(m->pipe, GSTX_FORMAT_TIME, GSTX_SEEK_FLUSH | GSTX_SEEK_KEY_UNIT, 0);
}

int moviedec_frame(MovieDec* m, double t, const uint32_t** pixels)
{
    if (!m || !m->pipe)
        return 0;
    if (m->have && t < m->frame_t - 1e-6 && !rewind_movie(m))
        return 0;
    int changed = 0;
    for (;;)
    {
        if (!m->next)
        {
            if (m->ended)
                break; /* the end: the last frame stays */
            void* s = g_gst.app_sink_try_pull_sample(m->sink, 2 * GSTX_SECOND);
            if (!s)
            {
                char why[300];
                if (!g_gst.app_sink_is_eos(m->sink) && gst_error(m->pipe, why, sizeof why))
                    rt_log("[movie] %s: %s\n", m->file.path, why);
                m->ended = 1; /* its end, an error, or a decoder that stalled */
                break;
            }
            GstBufferX* b = (GstBufferX*)g_gst.sample_get_buffer(s);
            m->next = s;
            m->next_t = b && b->pts != GSTX_NONE ? (double)b->pts / 1e9 : (m->have ? m->frame_t : 0.0);
        }
        if (m->have && m->next_t > t)
            break;
        if (take(m, m->next))
            m->frame_t = m->next_t, m->have = changed = 1;
        g_gst.mini_object_unref(m->next), m->next = NULL;
    }
    if (changed)
        *pixels = m->frame;
    return changed;
}

void moviedec_close(MovieDec* m)
{
    if (!m)
        return;
    if (m->next)
        g_gst.mini_object_unref(m->next);
    gst_pipeline_stop(m->pipe, m->sink);
    gst_file_done(&m->file);
    free(m->frame);
    free(m);
}
