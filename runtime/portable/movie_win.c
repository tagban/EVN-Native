/* movie.h on Windows: Media Foundation's Source Reader reads the movie (QuickTime's .mov and MPEG-4,
 * with the codecs Windows has; Nova's Holovid movies are MPEG-4 Part 2, which Windows decodes) and,
 * with its video processing on, hands out frames as RGB32. A movie inside a zip is copied to the
 * temporary folder first, as movie_mac.m does. mf_common.h starts Media Foundation per thread. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mf_common.h"
#include "movie.h"
#include "runtime.h"

struct MovieDec
{
    IMFSourceReader* r;
    IMFSample* next;        /* read, not shown yet */
    LONGLONG next_pts;      /* its time, 100 ns */
    int w, h;
    LONG stride;            /* the reader's, when its buffers aren't 2D */
    uint32_t* frame;        /* the last frame handed out, 0x00RRGGBB */
    double frame_t;         /* its time */
    int have, ended;
    MfFile file;            /* the file, or a copy of a movie in a zip */
    int started;            /* mf_start's, for mf_stop */
};

MovieDec* moviedec_open(const char* path, int* w, int* h, double* seconds)
{
    MovieDec* m = (MovieDec*)calloc(1, sizeof *m);
    if (!m)
        return NULL;
    m->started = mf_start();
    IMFAttributes* attrs = NULL;
    IMFMediaType* want = NULL;
    IMFMediaType* got = NULL;
    const char* why = "can't be decoded here";
    if (!m->started || !mf_file(path, &m->file))
        goto fail;
    if (FAILED(MFCreateAttributes(&attrs, 1)))
        goto fail;
    /* YUV to RGB32 by the reader (Windows 7 on) */
    IMFAttributes_SetUINT32(attrs, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromURL(m->file.wide, attrs, &m->r)))
        goto fail;
    IMFSourceReader_SetStreamSelection(m->r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(IMFSourceReader_SetStreamSelection(m->r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)))
    {
        why = "no pictures";
        goto fail;
    }
    if (FAILED(MFCreateMediaType(&want)))
        goto fail;
    IMFMediaType_SetGUID(want, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(want, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    if (FAILED(IMFSourceReader_SetCurrentMediaType(m->r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, want)))
        goto fail;
    if (FAILED(IMFSourceReader_GetCurrentMediaType(m->r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &got)))
        goto fail;
    UINT64 size = 0;
    IMFMediaType_GetUINT64(got, &MF_MT_FRAME_SIZE, &size);
    m->w = (int)(size >> 32), m->h = (int)(size & 0xFFFFFFFFu);
    UINT32 stride = 0;
    m->stride = SUCCEEDED(IMFMediaType_GetUINT32(got, &MF_MT_DEFAULT_STRIDE, &stride)) ? (LONG)stride : (LONG)m->w * 4;
    PROPVARIANT dur;
    PropVariantInit(&dur);
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(m->r, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &dur)))
        *seconds = (double)dur.uhVal.QuadPart / 1e7;
    PropVariantClear(&dur);
    if (m->w <= 0 || m->h <= 0 || !(m->frame = (uint32_t*)calloc((size_t)m->w * (size_t)m->h, 4)))
        goto fail;
    IMFMediaType_Release(want);
    IMFMediaType_Release(got);
    IMFAttributes_Release(attrs);
    *w = m->w, *h = m->h;
    return m;
fail:
    rt_log("[movie] %s: %s\n", path, why);
    if (want)
        IMFMediaType_Release(want);
    if (got)
        IMFMediaType_Release(got);
    if (attrs)
        IMFAttributes_Release(attrs);
    moviedec_close(m);
    return NULL;
}

/* a decoded frame into m->frame */
static int take(MovieDec* m, IMFSample* s)
{
    IMFMediaBuffer* buf = NULL;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(s, &buf)))
        return 0;
    IMF2DBuffer* b2 = NULL;
    BYTE* row0 = NULL;
    LONG pitch = 0;
    BYTE* flat = NULL;
    DWORD len = 0;
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf, &IID_IMF2DBuffer, (void**)&b2)) &&
        SUCCEEDED(IMF2DBuffer_Lock2D(b2, &row0, &pitch)))
        ;
    else if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &flat, NULL, &len)))
    {
        /* a negative stride is a picture stored bottom up: its first row is the buffer's last */
        pitch = m->stride;
        row0 = pitch < 0 ? flat + (size_t)(-pitch) * (size_t)(m->h - 1) : flat;
        if ((size_t)(pitch < 0 ? -pitch : pitch) * (size_t)m->h > len)
            row0 = NULL;
    }
    for (int y = 0; row0 && y < m->h; ++y)
    {
        const uint32_t* src = (const uint32_t*)(row0 + (ptrdiff_t)y * pitch); /* B, G, R, X: 0xXXRRGGBB */
        uint32_t* d = m->frame + (size_t)y * (size_t)m->w;
        for (int x = 0; x < m->w; ++x)
            d[x] = src[x] & 0xFFFFFFu;
    }
    int ok = row0 != NULL;
    if (b2)
    {
        if (row0 && !flat)
            IMF2DBuffer_Unlock2D(b2);
        IMF2DBuffer_Release(b2);
    }
    if (flat)
        IMFMediaBuffer_Unlock(buf);
    IMFMediaBuffer_Release(buf);
    return ok;
}

/* from the start again (an earlier time: a movie that loops) */
static int rewind_movie(MovieDec* m)
{
    if (m->next)
        IMFSample_Release(m->next), m->next = NULL;
    PROPVARIANT at;
    PropVariantInit(&at);
    at.vt = VT_I8;
    at.hVal.QuadPart = 0;
    static const GUID time_format = { 0 }; /* GUID_NULL: 100 ns units */
    HRESULT hr = IMFSourceReader_SetCurrentPosition(m->r, &time_format, &at);
    m->have = m->ended = 0;
    return SUCCEEDED(hr);
}

int moviedec_frame(MovieDec* m, double t, const uint32_t** pixels)
{
    if (!m || !m->r)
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
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample* s = NULL;
            if (FAILED(IMFSourceReader_ReadSample(m->r, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, &ts, &s)))
            {
                m->ended = 1;
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
                m->ended = 1;
            if (!s)
                continue; /* a gap, or the end */
            m->next = s, m->next_pts = ts;
        }
        double pts = (double)m->next_pts / 1e7;
        if (m->have && pts > t)
            break;
        if (take(m, m->next))
            m->frame_t = pts, m->have = changed = 1;
        IMFSample_Release(m->next), m->next = NULL;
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
        IMFSample_Release(m->next);
    if (m->r)
        IMFSourceReader_Release(m->r);
    mf_file_done(&m->file);
    if (m->started)
        mf_stop();
    free(m->frame);
    free(m);
}
