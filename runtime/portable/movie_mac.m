/* movie.h on Apple platforms: AVFoundation reads the movie (QuickTime's .mov and MPEG-4, with the
 * codecs the system has; Nova's Holovid movies are MPEG-4 Part 2) and hands out frames as BGRA.
 * A movie inside a zip is copied to the temporary folder first, as AVFoundation reads only files.
 * Built without ARC: what is made here is released here. */
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "evn.h"
#include "movie.h"
#include "runtime.h"
#include "vfile.h"

struct MovieDec
{
    AVURLAsset* asset;
    AVAssetTrack* track;
    AVAssetReader* reader;
    AVAssetReaderTrackOutput* out;
    CMSampleBufferRef next; /* read, not shown yet */
    int w, h;
    uint32_t* frame;        /* the last frame handed out, 0x00RRGGBB */
    double frame_t;         /* its time */
    int have;
    char tmp[1024];         /* a copy of a movie in a zip, removed at close */
};

static void stop_reading(MovieDec* m)
{
    if (m->next)
        CFRelease(m->next), m->next = NULL;
    if (m->reader)
        [m->reader cancelReading];
    [m->out release], m->out = nil;
    [m->reader release], m->reader = nil;
}

/* reading from the start */
static int start_reading(MovieDec* m)
{
    stop_reading(m);
    NSError* err = nil;
    m->reader = [[AVAssetReader alloc] initWithAsset:m->asset error:&err];
    if (!m->reader)
        return 0;
    NSDictionary* fmt = @{ (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA) };
    m->out = [[AVAssetReaderTrackOutput alloc] initWithTrack:m->track outputSettings:fmt];
    m->out.alwaysCopiesSampleData = NO;
    if (![m->reader canAddOutput:m->out])
        return 0;
    [m->reader addOutput:m->out];
    m->have = 0;
    return [m->reader startReading] ? 1 : 0;
}

MovieDec* moviedec_open(const char* path, int* w, int* h, double* seconds)
{
    @autoreleasepool
    {
        MovieDec* m = (MovieDec*)calloc(1, sizeof *m);
        if (!m)
            return NULL;
        const char* use = path;
        if (access(path, R_OK) != 0) /* in a zip, or spelled otherwise on the disk: a copy */
        {
            size_t n = 0;
            unsigned char* d = vf_load(path, &n);
            if (!d)
            {
                free(m);
                return NULL;
            }
            const char* base = strrchr(path, '/');
            snprintf(m->tmp, sizeof m->tmp, "%sevn-movie-%d-%s", [NSTemporaryDirectory() fileSystemRepresentation],
                (int)getpid(), base ? base + 1 : path);
            FILE* f = fopen(m->tmp, "wb");
            size_t wrote = f ? fwrite(d, 1, n, f) : 0;
            if (f)
                fclose(f);
            free(d);
            if (wrote != n)
            {
                unlink(m->tmp);
                free(m);
                return NULL;
            }
            use = m->tmp;
        }
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:use]];
        m->asset = [[AVURLAsset alloc] initWithURL:url options:nil];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" /* the synchronous calls: a local file */
        NSArray* tracks = [m->asset tracksWithMediaType:AVMediaTypeVideo];
        if (tracks.count)
        {
            m->track = [tracks[0] retain];
            CGSize sz = m->track.naturalSize;
            m->w = (int)sz.width, m->h = (int)sz.height;
            *seconds = CMTimeGetSeconds(m->asset.duration);
        }
#pragma clang diagnostic pop
        if (!m->track || m->w <= 0 || m->h <= 0 || !start_reading(m) ||
            !(m->frame = (uint32_t*)calloc((size_t)m->w * (size_t)m->h, 4)))
        {
            rt_log("[movie] %s: %s\n", path, m->track ? "can't be decoded here" : "no pictures");
            moviedec_close(m);
            return NULL;
        }
        *w = m->w, *h = m->h;
        return m;
    }
}

/* a decoded frame into m->frame */
static int take(MovieDec* m, CMSampleBufferRef sb)
{
    CVImageBufferRef ib = CMSampleBufferGetImageBuffer(sb);
    if (!ib)
        return 0;
    CVPixelBufferLockBaseAddress(ib, kCVPixelBufferLock_ReadOnly);
    const unsigned char* p = (const unsigned char*)CVPixelBufferGetBaseAddress(ib);
    size_t stride = CVPixelBufferGetBytesPerRow(ib);
    int w = (int)CVPixelBufferGetWidth(ib), h = (int)CVPixelBufferGetHeight(ib);
    if (w > m->w)
        w = m->w;
    if (h > m->h)
        h = m->h;
    for (int y = 0; p && y < h; ++y)
    {
        const uint32_t* s = (const uint32_t*)(p + (size_t)y * stride); /* B, G, R, A: 0xAARRGGBB */
        uint32_t* d = m->frame + (size_t)y * (size_t)m->w;
        for (int x = 0; x < w; ++x)
            d[x] = s[x] & 0xFFFFFFu;
    }
    CVPixelBufferUnlockBaseAddress(ib, kCVPixelBufferLock_ReadOnly);
    return p != NULL;
}

int moviedec_frame(MovieDec* m, double t, const uint32_t** pixels)
{
    if (!m)
        return 0;
    @autoreleasepool
    {
        if (m->have && t < m->frame_t - 1e-6 && !start_reading(m)) /* earlier: from the start again */
            return 0;
        int changed = 0;
        for (;;)
        {
            if (!m->next && !(m->next = [m->out copyNextSampleBuffer]))
                break; /* the end: the last frame stays */
            double pts = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(m->next));
            if (m->have && pts > t)
                break;
            if (take(m, m->next))
                m->frame_t = pts, m->have = changed = 1;
            CFRelease(m->next), m->next = NULL;
        }
        if (changed)
            *pixels = m->frame;
        return changed;
    }
}

void moviedec_close(MovieDec* m)
{
    if (!m)
        return;
    @autoreleasepool
    {
        stop_reading(m);
        [m->track release];
        [m->asset release];
    }
    if (m->tmp[0])
        unlink(m->tmp);
    free(m->frame);
    free(m);
}
