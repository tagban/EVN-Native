/* Where finished frames go (ddraw.c hands over the visible part of the screen as 0x00RRGGBB):
 * the game's window (user32_present), and PNG files on request.
 *   EVN_SHOT=<folder>      write <folder>/frame-NNNNNN.png ...
 *   EVN_SHOT_EVERY=<n>     ... every n-th frame (default 60), and the first
 *   EVN_HEADLESS=1         nothing drawn in the window (a count and the PNGs only) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evn.h"
#include "runtime.h"
#include "shell.h"
#include "user32.h"

static uint32_t crc_table[256];

static uint32_t crc(uint32_t c, const unsigned char* p, size_t n)
{
    if (!crc_table[1])
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t v = i;
            for (int k = 0; k < 8; ++k)
                v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            crc_table[i] = v;
        }
    c = ~c;
    while (n--)
        c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

static void be32(unsigned char* p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24), p[1] = (unsigned char)(v >> 16), p[2] = (unsigned char)(v >> 8), p[3] = (unsigned char)v;
}

static void chunk(FILE* f, const char* type, const unsigned char* data, uint32_t n)
{
    unsigned char h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n)
        fwrite(data, 1, n, f);
    uint32_t c = crc(crc(0, (const unsigned char*)type, 4), data, n);
    be32(h, c);
    fwrite(h, 1, 4, f);
}

/* An RGB PNG, the pixel rows deflated as stored (uncompressed) blocks: simple, and a frame is under
 * a megabyte at the game's sizes. */
int png_write(const char* path, const uint32_t* px, int w, int h)
{
    FILE* f = fopen(path, "wb");
    if (!f)
        return 0;
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13];
    be32(ihdr, (uint32_t)w), be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = 0, ihdr[11] = 0, ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    size_t raw_n = (size_t)h * (size_t)(1 + 3 * w);
    unsigned char* raw = (unsigned char*)malloc(raw_n);
    unsigned char* q = raw;
    for (int y = 0; y < h; ++y)
    {
        *q++ = 0;
        for (int x = 0; x < w; ++x)
        {
            uint32_t v = px[(size_t)y * (size_t)w + (size_t)x];
            *q++ = (unsigned char)(v >> 16), *q++ = (unsigned char)(v >> 8), *q++ = (unsigned char)v;
        }
    }
    size_t blocks = (raw_n + 65534) / 65535;
    size_t z_n = 2 + raw_n + 5 * blocks + 4;
    unsigned char* z = (unsigned char*)malloc(z_n);
    unsigned char* o = z;
    *o++ = 0x78, *o++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; ++i)
        a = (a + raw[i]) % 65521, b = (b + a) % 65521;
    for (size_t at = 0; at < raw_n; at += 65535)
    {
        size_t n = raw_n - at < 65535 ? raw_n - at : 65535;
        *o++ = at + n == raw_n;
        *o++ = (unsigned char)n, *o++ = (unsigned char)(n >> 8);
        *o++ = (unsigned char)~n, *o++ = (unsigned char)(~n >> 8);
        memcpy(o, raw + at, n);
        o += n;
    }
    be32(o, (b << 16) | a);
    o += 4;
    chunk(f, "IDAT", z, (uint32_t)(o - z));
    chunk(f, "IEND", NULL, 0);
    free(raw);
    free(z);
    return fclose(f) == 0;
}

void present_frame(const uint32_t* px, int w, int h)
{
    static unsigned long long n;
    static char dir_copy[1024]; /* copied: getenv's pointer moves when the environment changes */
    static const char* dir;
    static unsigned long long every;
    static int init, headless;
    if (!init)
    {
        init = 1;
        headless = getenv("EVN_HEADLESS") && *getenv("EVN_HEADLESS") && *getenv("EVN_HEADLESS") != '0';
        user32_save_png = png_write;
        if (getenv("EVN_SHOT"))
            snprintf(dir_copy, sizeof dir_copy, "%s", getenv("EVN_SHOT")), dir = dir_copy;
        every = getenv("EVN_SHOT_EVERY") ? strtoull(getenv("EVN_SHOT_EVERY"), NULL, 10) : 60;
        if (!every)
            every = 1;
    }
    static uint64_t t_last;
    if (n % 600 == 0)
    {
        uint64_t t = rt_monotonic_ns();
        if (n)
            rt_log("[present] frame %llu: %d x %d, %.1f a second\n", n, w, h, 600e9 / (double)(t - t_last));
        else
            rt_log("[present] frame %llu: %d x %d\n", n, w, h);
        t_last = t;
    }
    if (!headless)
        shell_present(px, w, h);
    else
    {
        user32_frame_headless(px, w, h); /* scripted input and "shot" still need the frame clock */
        shell_headless(px, w, h); /* the shell still needs the frame's size: steering bands, buttons */
    }
    if (dir && n % every == 0)
    {
        char path[1024];
        snprintf(path, sizeof path, "%s/frame-%06llu.png", dir, n);
        if (!png_write(path, px, w, h))
            rt_log("[present] cannot write %s\n", path);
    }
    ++n;
}
