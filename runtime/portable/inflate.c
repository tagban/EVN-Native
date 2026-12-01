/* DEFLATE (RFC 1951) decoding, for zip files read in place (vfile.c). Written from the RFC, in the
 * manner of Mark Adler's puff: canonical Huffman codes decoded a bit at a time. The output's size is
 * known beforehand (the zip says it), so it all goes into one buffer. */
#include <stdint.h>
#include <string.h>

#include "inflate.h"

typedef struct
{
    const uint8_t* in;
    size_t in_n, in_pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t* out;
    size_t out_n, out_pos;
    int err;
} Inf;

typedef struct
{
    short count[16];  /* codes of each length */
    short symbol[288]; /* the symbols, ordered by code */
} Huff;

static int bits(Inf* s, int need)
{
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need)
    {
        if (s->in_pos >= s->in_n)
        {
            s->err = 1;
            return 0;
        }
        v |= (uint32_t)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int stored(Inf* s)
{
    s->bitbuf = 0, s->bitcnt = 0; /* to the next byte */
    if (s->in_pos + 4 > s->in_n)
        return 1;
    unsigned len = s->in[s->in_pos] | s->in[s->in_pos + 1] << 8;
    unsigned nlen = s->in[s->in_pos + 2] | s->in[s->in_pos + 3] << 8;
    s->in_pos += 4;
    if (len != (~nlen & 0xFFFFu) || s->in_pos + len > s->in_n || s->out_pos + len > s->out_n)
        return 1;
    memcpy(s->out + s->out_pos, s->in + s->in_pos, len);
    s->in_pos += len, s->out_pos += len;
    return 0;
}

/* the symbol of the next code, or -1 */
static int decode(Inf* s, const Huff* h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len)
    {
        code |= bits(s, 1);
        if (s->err)
            return -1;
        int count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

/* the code from each symbol's length: 0 if complete, >0 if incomplete, <0 if over-subscribed */
static int construct(Huff* h, const short* length, int n)
{
    for (int len = 0; len < 16; ++len)
        h->count[len] = 0;
    for (int sym = 0; sym < n; ++sym)
        h->count[length[sym]]++;
    if (h->count[0] == n)
        return 0;
    int left = 1;
    for (int len = 1; len < 16; ++len)
    {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
            return left;
    }
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; ++len)
        offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int sym = 0; sym < n; ++sym)
        if (length[sym])
            h->symbol[offs[length[sym]]++] = (short)sym;
    return left;
}

static const short LBASE[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
    131, 163, 195, 227, 258 };
static const short LEXT[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const short DBASE[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const short DEXT[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
    13, 13 };

static int codes(Inf* s, const Huff* lencode, const Huff* distcode)
{
    for (;;)
    {
        int sym = decode(s, lencode);
        if (sym < 0)
            return 1;
        if (sym < 256)
        {
            if (s->out_pos >= s->out_n)
                return 1;
            s->out[s->out_pos++] = (uint8_t)sym;
        }
        else if (sym == 256)
            return 0;
        else
        {
            sym -= 257;
            if (sym >= 29)
                return 1;
            size_t len = (size_t)LBASE[sym] + (size_t)bits(s, LEXT[sym]);
            int dsym = decode(s, distcode);
            if (dsym < 0 || dsym >= 30)
                return 1;
            size_t dist = (size_t)DBASE[dsym] + (size_t)bits(s, DEXT[dsym]);
            if (s->err || dist > s->out_pos || s->out_pos + len > s->out_n)
                return 1;
            uint8_t* o = s->out + s->out_pos;
            for (size_t i = 0; i < len; ++i) /* may overlap itself: byte by byte */
                o[i] = o[(ptrdiff_t)i - (ptrdiff_t)dist];
            s->out_pos += len;
        }
    }
}

static int fixed(Inf* s)
{
    static Huff lencode, distcode;
    static int built;
    if (!built)
    {
        short lengths[288];
        int sym = 0;
        for (; sym < 144; ++sym)
            lengths[sym] = 8;
        for (; sym < 256; ++sym)
            lengths[sym] = 9;
        for (; sym < 280; ++sym)
            lengths[sym] = 7;
        for (; sym < 288; ++sym)
            lengths[sym] = 8;
        construct(&lencode, lengths, 288);
        for (sym = 0; sym < 30; ++sym)
            lengths[sym] = 5;
        construct(&distcode, lengths, 30);
        built = 1;
    }
    return codes(s, &lencode, &distcode);
}

static int dynamic(Inf* s)
{
    static const short ORDER[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    short lengths[320];
    Huff lencode, distcode;
    int nlen = bits(s, 5) + 257, ndist = bits(s, 5) + 1, ncode = bits(s, 4) + 4;
    if (s->err || nlen > 286 || ndist > 30)
        return 1;
    int index = 0;
    for (; index < ncode; ++index)
        lengths[ORDER[index]] = (short)bits(s, 3);
    for (; index < 19; ++index)
        lengths[ORDER[index]] = 0;
    if (s->err || construct(&lencode, lengths, 19) != 0)
        return 1;
    index = 0;
    while (index < nlen + ndist)
    {
        int sym = decode(s, &lencode);
        if (sym < 0)
            return 1;
        if (sym < 16)
            lengths[index++] = (short)sym;
        else
        {
            short len = 0;
            if (sym == 16)
            {
                if (!index)
                    return 1;
                len = lengths[index - 1];
                sym = 3 + bits(s, 2);
            }
            else if (sym == 17)
                sym = 3 + bits(s, 3);
            else
                sym = 11 + bits(s, 7);
            if (s->err || index + sym > nlen + ndist)
                return 1;
            while (sym--)
                lengths[index++] = len;
        }
    }
    if (!lengths[256])
        return 1;
    /* an incomplete code is allowed only with a single length-1 code (RFC 1951 3.2.7) */
    int e = construct(&lencode, lengths, nlen);
    if (e < 0 || (e > 0 && nlen - lencode.count[0] != 1))
        return 1;
    e = construct(&distcode, lengths + nlen, ndist);
    if (e < 0 || (e > 0 && ndist - distcode.count[0] != 1))
        return 1;
    return codes(s, &lencode, &distcode);
}

size_t inflate_raw(const void* in, size_t in_n, void* out, size_t out_n)
{
    Inf s;
    memset(&s, 0, sizeof s);
    s.in = (const uint8_t*)in, s.in_n = in_n;
    s.out = (uint8_t*)out, s.out_n = out_n;
    int last;
    do
    {
        last = bits(&s, 1);
        int type = bits(&s, 2);
        if (s.err)
            return (size_t)-1;
        int e = type == 0 ? stored(&s) : type == 1 ? fixed(&s) : type == 2 ? dynamic(&s) : 1;
        if (e || s.err)
            return (size_t)-1;
    } while (!last);
    return s.out_pos;
}
