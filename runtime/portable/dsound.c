/* DirectSound in software, over SDL3 audio.
 *
 * CE's sound code (0x4D6290, 0x507300) loads DSOUND.DLL by name and uses DirectSound when
 * DirectSoundCreate is there, and waveOut only when it isn't. With DirectSound it makes a primary
 * buffer (SetFormat, Get/SetVolume) and one looping secondary buffer of 16 KB (4096 frames, 186 ms
 * at 22050 Hz), which its mixer keeps filled just ahead of the play cursor (GetCurrentPosition,
 * Lock, Unlock). Through waveOut it mixes chunks of the same size and keeps several queued, so a
 * shot was heard half a second or more after it was seen.
 *
 * Here each secondary buffer that plays feeds an SDL audio stream from its callback, which moves
 * the play cursor as the device takes the bytes: the cursor the game reads is what was last handed
 * to the device. Without a device (EVN_NOAUDIO=1, or none found) the cursor moves by the clock.
 * Volume is DirectSound's (hundredths of a decibel), the primary's over each buffer's, and the
 * player's mute (wave_mute) over both. Pan isn't applied: CE pans in its own mixer. */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evn.h"
#include "gwin.h"
#include "thunk.h"

#define DS_OK 0u
#define DSERR_INVALIDPARAM 0x80070057u
#define DSERR_INVALIDCALL 0x88780032u
#define DSERR_NOAGGREGATION 0x80040110u
#define DSERR_OUTOFMEMORY 0x8007000Eu
#define DSERR_UNSUPPORTED 0x80004001u
#define DSERR_BADFORMAT 0x88780064u

#define DSBCAPS_PRIMARYBUFFER 0x1u
#define DSBPLAY_LOOPING 0x1u
#define DSBLOCK_FROMWRITECURSOR 0x1u
#define DSBLOCK_ENTIREBUFFER 0x2u
#define DSBSTATUS_PLAYING 0x1u
#define DSBSTATUS_LOOPING 0x4u

#define MAX_BUF 32

typedef struct Buf
{
    int used, primary, refs;
    uint32_t com;  /* the guest's pointer: { vtable, index } */
    uint32_t mem;  /* the sound data, in guest memory (secondary buffers) */
    uint32_t size; /* bytes */
    uint32_t flags;
    int rate, channels, bits, align;
    uint32_t freq;  /* SetFrequency: the rate it plays at */
    uint32_t pos;   /* play cursor, bytes */
    int playing, looping;
    int32_t volume, pan; /* hundredths of a decibel; -10000 .. 10000 */
    SDL_AudioStream* stream;
    uint64_t last_ns; /* without a device: when the cursor last moved */
} Buf;

static Buf g_buf[MAX_BUF];
static SDL_Mutex* g_lock;
static int g_audio = -1; /* SDL audio up: 1, not available: 0, not tried: -1 */
static int g_mute;
static uint32_t g_ds, g_ds_refs, g_vt_ds, g_vt_buf;

static float db_gain(int32_t v) { return v <= -10000 ? 0.0f : v >= 0 ? 1.0f : powf(10.0f, (float)v / 2000.0f); }

static Buf* primary(void)
{
    for (int i = 0; i < MAX_BUF; ++i)
        if (g_buf[i].used && g_buf[i].primary)
            return &g_buf[i];
    return NULL;
}

/* with the lock held */
static void apply_gain(Buf* b)
{
    if (!b->stream)
        return;
    Buf* p = primary();
    float gain = g_mute ? 0.0f : db_gain(b->volume) * (p ? db_gain(p->volume) : 1.0f);
    SDL_SetAudioStreamGain(b->stream, gain);
}

static Buf* buf_of(uint32_t self)
{
    uint32_t i = rd32(self + 4);
    return i < MAX_BUF && g_buf[i].used && g_buf[i].com == self ? &g_buf[i] : NULL;
}

/* without a device: the cursor moves by the clock; with the lock held */
static void advance(Buf* b)
{
    if (b->stream || b->primary || !b->size)
        return;
    uint64_t now = SDL_GetTicksNS();
    if (b->playing)
    {
        uint64_t bytes = (now - b->last_ns) * (uint64_t)(b->freq * (uint32_t)b->align) / 1000000000ull;
        bytes -= bytes % (uint64_t)b->align;
        if (!bytes)
            return; /* keep last_ns: the remainder counts next time */
        uint64_t p = b->pos + bytes;
        if (p >= b->size && !b->looping)
            b->pos = 0, b->playing = 0;
        else
            b->pos = (uint32_t)(p % b->size);
    }
    b->last_ns = now;
}

/* the device wants more: from the play cursor on, round the ring if it loops */
static void SDLCALL feed(void* user, SDL_AudioStream* s, int want, int total)
{
    (void)total;
    Buf* b = (Buf*)user;
    static int trace = -1, logged;
    if (trace < 0)
        trace = getenv("EVN_TRACE_DSOUND") && *getenv("EVN_TRACE_DSOUND") == '1';
    if (trace && logged < 40)
        logged++, rt_log("[dsound] device takes %d bytes at %u\n", want, b->pos);
    SDL_LockMutex(g_lock);
    while (want > 0 && b->used && b->playing && b->size)
    {
        uint32_t n = b->size - b->pos;
        if ((uint32_t)want < n)
            n = (uint32_t)want - (uint32_t)want % (uint32_t)b->align;
        if (!n)
            break;
        SDL_PutAudioStreamData(s, GUEST_PTR(b->mem + b->pos), (int)n);
        want -= (int)n;
        b->pos += n;
        if (b->pos >= b->size)
        {
            b->pos = 0;
            if (!b->looping)
                b->playing = 0;
        }
    }
    SDL_UnlockMutex(g_lock);
}

static int audio_up(void)
{
    if (g_audio < 0)
    {
        const char* off = getenv("EVN_NOAUDIO");
        g_audio = !(off && *off && *off != '0') && SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (!g_audio)
            rt_log("[dsound] no audio device%s: sound plays in silence\n", off ? " (EVN_NOAUDIO)" : "");
    }
    return g_audio;
}

static void log_once(const char* what)
{
    static const char* seen[32];
    static unsigned n;
    for (unsigned i = 0; i < n; ++i)
        if (seen[i] == what)
            return;
    if (n < 32)
        seen[n++] = what;
    rt_log("[dsound] %s\n", what);
}

/* --- IDirectSoundBuffer ------------------------------------------------------------------------- */
#define SELF_BUF(nargs)                    \
    Buf* b = buf_of(ARG(0));               \
    if (!b)                                \
        RET(DSERR_INVALIDPARAM, nargs)

static void B_QueryInterface(Guest* g)
{
    SELF_BUF(3);
    SDL_LockMutex(g_lock);
    b->refs++;
    SDL_UnlockMutex(g_lock);
    if (ARG(2))
        wr32(ARG(2), b->com);
    RET(DS_OK, 3);
}

static void B_AddRef(Guest* g)
{
    SELF_BUF(1);
    SDL_LockMutex(g_lock);
    int r = ++b->refs;
    SDL_UnlockMutex(g_lock);
    RET(r, 1);
}

static void B_Release(Guest* g)
{
    SELF_BUF(1);
    SDL_LockMutex(g_lock);
    int r = --b->refs;
    SDL_AudioStream* s = NULL;
    if (r <= 0)
    {
        s = b->stream;
        b->stream = NULL, b->playing = 0, b->used = 0;
        r = 0;
    }
    SDL_UnlockMutex(g_lock);
    if (s)
        SDL_DestroyAudioStream(s); /* outside the lock: its callback takes it */
    RET(r, 1);
}

/* GetCaps(this, DSBCAPS*): dwSize, dwFlags, dwBufferBytes, dwUnlockTransferRate, dwPlayCpuOverhead */
static void B_GetCaps(Guest* g)
{
    SELF_BUF(2);
    uint32_t c = ARG(1);
    if (!c)
        RET(DSERR_INVALIDPARAM, 2);
    wr32(c + 4, b->flags), wr32(c + 8, b->size), wr32(c + 12, 0), wr32(c + 16, 0);
    RET(DS_OK, 2);
}

/* GetCurrentPosition(this, DWORD* play, DWORD* write): the write cursor is the play cursor, since
 * what's before it has gone to the device already */
static void B_GetCurrentPosition(Guest* g)
{
    SELF_BUF(3);
    SDL_LockMutex(g_lock);
    advance(b);
    uint32_t p = b->pos;
    SDL_UnlockMutex(g_lock);
    if (ARG(1))
        wr32(ARG(1), p);
    if (ARG(2))
        wr32(ARG(2), p);
    RET(DS_OK, 3);
}

static void write_format(Buf* b, uint32_t f)
{
    wr16(f, 1), wr16(f + 2, (uint16_t)b->channels), wr32(f + 4, (uint32_t)b->rate);
    wr32(f + 8, (uint32_t)(b->rate * b->align)), wr16(f + 12, (uint16_t)b->align), wr16(f + 14, (uint16_t)b->bits);
}

/* GetFormat(this, WAVEFORMATEX*, size, DWORD* written) */
static void B_GetFormat(Guest* g)
{
    SELF_BUF(4);
    if (ARG(1) && ARG(2) >= 16)
        write_format(b, ARG(1));
    if (ARG(3))
        wr32(ARG(3), 18);
    RET(DS_OK, 4);
}

static void B_GetVolume(Guest* g)
{
    SELF_BUF(2);
    if (ARG(1))
        wr32(ARG(1), (uint32_t)b->volume);
    RET(DS_OK, 2);
}

static void B_GetPan(Guest* g)
{
    SELF_BUF(2);
    if (ARG(1))
        wr32(ARG(1), (uint32_t)b->pan);
    RET(DS_OK, 2);
}

static void B_GetFrequency(Guest* g)
{
    SELF_BUF(2);
    if (ARG(1))
        wr32(ARG(1), b->freq);
    RET(DS_OK, 2);
}

static void B_GetStatus(Guest* g)
{
    SELF_BUF(2);
    SDL_LockMutex(g_lock);
    advance(b);
    uint32_t st = b->playing ? DSBSTATUS_PLAYING | (b->looping ? DSBSTATUS_LOOPING : 0) : 0;
    SDL_UnlockMutex(g_lock);
    if (ARG(1))
        wr32(ARG(1), st);
    RET(DS_OK, 2);
}

static void B_Initialize(Guest* g) { RET(DS_OK, 3); }

/* Lock(this, offset, bytes, void** p1, DWORD* n1, void** p2, DWORD* n2, flags): straight into the
 * buffer's memory, in two parts where it wraps */
static void B_Lock(Guest* g)
{
    SELF_BUF(8);
    if (b->primary || !b->size)
        RET(DSERR_INVALIDCALL, 8);
    uint32_t off = ARG(1), n = ARG(2), flags = ARG(7);
    SDL_LockMutex(g_lock);
    advance(b);
    if (flags & DSBLOCK_FROMWRITECURSOR)
        off = b->pos;
    SDL_UnlockMutex(g_lock);
    if (flags & DSBLOCK_ENTIREBUFFER)
        off = 0, n = b->size;
    if (off >= b->size || n > b->size)
        RET(DSERR_INVALIDPARAM, 8);
    static int trace = -1;
    if (trace < 0)
        trace = getenv("EVN_TRACE_DSOUND") && *getenv("EVN_TRACE_DSOUND") == '1';
    if (trace) /* how far ahead of the play cursor the game writes */
        rt_log("[dsound] Lock %u bytes at %u, play cursor %u: %u ahead\n", n, off, b->pos,
            (off + b->size - b->pos) % b->size);
    uint32_t n1 = n < b->size - off ? n : b->size - off;
    if (ARG(3))
        wr32(ARG(3), b->mem + off);
    if (ARG(4))
        wr32(ARG(4), n1);
    if (ARG(5))
        wr32(ARG(5), n > n1 ? b->mem : 0);
    if (ARG(6))
        wr32(ARG(6), n - n1);
    RET(DS_OK, 8);
}

/* Play(this, reserved, priority, flags) */
static void B_Play(Guest* g)
{
    SELF_BUF(4);
    log_once("Play");
    SDL_LockMutex(g_lock);
    advance(b);
    b->looping = (ARG(3) & DSBPLAY_LOOPING) != 0;
    if (!b->playing)
        b->last_ns = SDL_GetTicksNS();
    b->playing = 1;
    SDL_UnlockMutex(g_lock);
    RET(DS_OK, 4);
}

static void B_SetCurrentPosition(Guest* g)
{
    SELF_BUF(2);
    SDL_LockMutex(g_lock);
    if (b->size)
        b->pos = (ARG(1) % b->size) - (ARG(1) % b->size) % (uint32_t)b->align;
    b->last_ns = SDL_GetTicksNS();
    SDL_UnlockMutex(g_lock);
    RET(DS_OK, 2);
}

static int read_format(Buf* b, uint32_t f)
{
    if (!f || rd16(f) != 1) /* WAVE_FORMAT_PCM */
        return 0;
    int ch = rd16(f + 2), rate = (int)rd32(f + 4), bits = rd16(f + 14);
    if ((ch != 1 && ch != 2) || (bits != 8 && bits != 16) || rate < 1000 || rate > 192000)
        return 0;
    b->channels = ch, b->rate = rate, b->bits = bits, b->align = ch * bits / 8, b->freq = (uint32_t)rate;
    return 1;
}

/* SetFormat(this, WAVEFORMATEX*): the primary's mixing format; nothing to change here */
static void B_SetFormat(Guest* g)
{
    SELF_BUF(2);
    if (!read_format(b, ARG(1)))
        RET(DSERR_BADFORMAT, 2);
    rt_log("[dsound] primary format: %d Hz, %d bits, %d channels\n", b->rate, b->bits, b->channels);
    RET(DS_OK, 2);
}

static void B_SetVolume(Guest* g)
{
    SELF_BUF(2);
    int32_t v = (int32_t)ARG(1);
    if (v > 0 || v < -10000)
        RET(DSERR_INVALIDPARAM, 2);
    SDL_LockMutex(g_lock);
    b->volume = v;
    for (int i = 0; i < MAX_BUF; ++i)
        if (g_buf[i].used)
            apply_gain(&g_buf[i]);
    SDL_UnlockMutex(g_lock);
    RET(DS_OK, 2);
}

static void B_SetPan(Guest* g)
{
    SELF_BUF(2);
    log_once("SetPan (not applied: CE pans in its own mixer)");
    b->pan = (int32_t)ARG(1);
    RET(DS_OK, 2);
}

static void B_SetFrequency(Guest* g)
{
    SELF_BUF(2);
    uint32_t f = ARG(1) ? ARG(1) : (uint32_t)b->rate;
    if (f < 100 || f > 200000)
        RET(DSERR_INVALIDPARAM, 2);
    SDL_LockMutex(g_lock);
    b->freq = f;
    if (b->stream)
        SDL_SetAudioStreamFrequencyRatio(b->stream, (float)f / (float)b->rate);
    SDL_UnlockMutex(g_lock);
    RET(DS_OK, 2);
}

static void B_Stop(Guest* g)
{
    SELF_BUF(1);
    SDL_LockMutex(g_lock);
    advance(b);
    b->playing = 0;
    SDL_UnlockMutex(g_lock);
    RET(DS_OK, 1);
}

static void B_Unlock(Guest* g) { RET(DS_OK, 5); }
static void B_Restore(Guest* g) { RET(DS_OK, 1); }

/* --- IDirectSound ------------------------------------------------------------------------------- */
static void D_QueryInterface(Guest* g)
{
    g_ds_refs++;
    if (ARG(2))
        wr32(ARG(2), g_ds);
    RET(DS_OK, 3);
}

static void D_AddRef(Guest* g) { RET(++g_ds_refs, 1); }
static void D_Release(Guest* g) { RET(g_ds_refs ? --g_ds_refs : 0, 1); }

/* CreateSoundBuffer(this, DSBUFFERDESC*, IDirectSoundBuffer**, outer): DSBUFFERDESC is dwSize,
 * dwFlags, dwBufferBytes, dwReserved, lpwfxFormat */
static void D_CreateSoundBuffer(Guest* g)
{
    uint32_t d = ARG(1), out = ARG(2);
    if (out)
        wr32(out, 0);
    if (ARG(3))
        RET(DSERR_NOAGGREGATION, 4);
    if (!d || !out)
        RET(DSERR_INVALIDPARAM, 4);
    uint32_t flags = rd32(d + 4), bytes = rd32(d + 8), fmt = rd32(d + 16);
    int prim = (flags & DSBCAPS_PRIMARYBUFFER) != 0;
    SDL_LockMutex(g_lock);
    int i = 0;
    while (i < MAX_BUF && g_buf[i].used)
        ++i;
    if (i == MAX_BUF)
    {
        SDL_UnlockMutex(g_lock);
        RET(DSERR_OUTOFMEMORY, 4);
    }
    Buf* b = &g_buf[i];
    memset(b, 0, sizeof *b);
    b->primary = prim, b->flags = flags, b->refs = 1;
    b->channels = 2, b->rate = 22050, b->bits = 16, b->align = 4, b->freq = 22050;
    if (!prim)
    {
        if (!read_format(b, fmt) || bytes < (uint32_t)b->align || bytes > 0x1000000u)
        {
            SDL_UnlockMutex(g_lock);
            RET(fmt ? DSERR_BADFORMAT : DSERR_INVALIDPARAM, 4);
        }
        b->size = bytes - bytes % (uint32_t)b->align;
        b->mem = gheap_alloc(b->size, 1);
        if (!b->mem)
        {
            SDL_UnlockMutex(g_lock);
            RET(DSERR_OUTOFMEMORY, 4);
        }
    }
    b->com = gheap_alloc(8, 1);
    wr32(b->com, g_vt_buf), wr32(b->com + 4, (uint32_t)i);
    b->used = 1;
    b->last_ns = SDL_GetTicksNS();
    SDL_UnlockMutex(g_lock);
    if (!prim && audio_up())
    {
        SDL_AudioSpec spec = { b->bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE, b->channels, b->rate };
        SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, b);
        if (s)
        {
            SDL_LockMutex(g_lock);
            b->stream = s;
            apply_gain(b);
            SDL_UnlockMutex(g_lock);
            SDL_ResumeAudioStreamDevice(s);
        }
        else
            rt_log("[dsound] SDL_OpenAudioDeviceStream: %s (this buffer plays in silence)\n", SDL_GetError());
    }
    rt_log("[dsound] buffer %d: %s, %u bytes, %d Hz, %d bits, %d channels\n", i, prim ? "primary" : "secondary", b->size,
        b->rate, b->bits, b->channels);
    wr32(out, b->com);
    RET(DS_OK, 4);
}

/* GetCaps(this, DSCAPS*): stereo, 8 and 16 bit, any rate */
static void D_GetCaps(Guest* g)
{
    uint32_t c = ARG(1);
    if (!c)
        RET(DSERR_INVALIDPARAM, 2);
    uint32_t size = rd32(c);
    memset(GUEST_PTR(c + 4), 0, size > 4 && size <= 96 ? size - 4 : 92);
    wr32(c + 4, 0x0F0Fu); /* PRIMARYMONO|STEREO|8BIT|16BIT, SECONDARYMONO|STEREO|8BIT|16BIT */
    wr32(c + 8, 100), wr32(c + 12, 192000);
    RET(DS_OK, 2);
}

static void D_DuplicateSoundBuffer(Guest* g)
{
    if (ARG(2))
        wr32(ARG(2), 0);
    RET(DSERR_UNSUPPORTED, 3);
}

static void D_SetCooperativeLevel(Guest* g) { RET(DS_OK, 3); }
static void D_Compact(Guest* g) { RET(DS_OK, 1); }

static void D_GetSpeakerConfig(Guest* g)
{
    if (ARG(1))
        wr32(ARG(1), 4); /* DSSPEAKER_STEREO */
    RET(DS_OK, 2);
}

static void D_SetSpeakerConfig(Guest* g) { RET(DS_OK, 2); }
static void D_Initialize(Guest* g) { RET(DS_OK, 2); }

/* DirectSoundCreate(GUID* device, IDirectSound** out, outer) */
static void sh_DirectSoundCreate(Guest* g)
{
    if (ARG(1))
        wr32(ARG(1), 0);
    if (ARG(2))
        RET(DSERR_NOAGGREGATION, 3);
    if (!ARG(1))
        RET(DSERR_INVALIDPARAM, 3);
    if (!g_vt_ds)
    {
        static const char* const DS[] = { "QueryInterface", "AddRef", "Release", "CreateSoundBuffer", "GetCaps",
            "DuplicateSoundBuffer", "SetCooperativeLevel", "Compact", "GetSpeakerConfig", "SetSpeakerConfig",
            "Initialize", NULL };
        static const char* const BUF[] = { "QueryInterface", "AddRef", "Release", "GetCaps", "GetCurrentPosition",
            "GetFormat", "GetVolume", "GetPan", "GetFrequency", "GetStatus", "Initialize", "Lock", "Play",
            "SetCurrentPosition", "SetFormat", "SetVolume", "SetPan", "SetFrequency", "Stop", "Unlock", "Restore", NULL };
        char full[96];
        int n = 0;
        while (DS[n])
            ++n;
        g_vt_ds = gheap_alloc(4u * (uint32_t)n, 1);
        for (int i = 0; i < n; ++i)
            snprintf(full, sizeof full, "IDirectSound::%s", DS[i]), wr32(g_vt_ds + 4u * (uint32_t)i, thunk_for("dsound.dll", full));
        n = 0;
        while (BUF[n])
            ++n;
        g_vt_buf = gheap_alloc(4u * (uint32_t)n, 1);
        for (int i = 0; i < n; ++i)
            snprintf(full, sizeof full, "IDirectSoundBuffer::%s", BUF[i]), wr32(g_vt_buf + 4u * (uint32_t)i, thunk_for("dsound.dll", full));
        g_ds = gheap_alloc(8, 1);
        wr32(g_ds, g_vt_ds);
    }
    if (!g_lock)
        g_lock = SDL_CreateMutex();
    g_ds_refs++;
    wr32(ARG(1), g_ds);
    rt_log("[dsound] DirectSoundCreate\n");
    RET(DS_OK, 3);
}

#define D(m, f) { "dsound.dll", "IDirectSound::" m, f }
#define B(m, f) { "dsound.dll", "IDirectSoundBuffer::" m, f }
static const ShimDef DSOUND[] = {
    { "dsound.dll", "DirectSoundCreate", sh_DirectSoundCreate },
    D("QueryInterface", D_QueryInterface), D("AddRef", D_AddRef), D("Release", D_Release),
    D("CreateSoundBuffer", D_CreateSoundBuffer), D("GetCaps", D_GetCaps), D("DuplicateSoundBuffer", D_DuplicateSoundBuffer),
    D("SetCooperativeLevel", D_SetCooperativeLevel), D("Compact", D_Compact), D("GetSpeakerConfig", D_GetSpeakerConfig),
    D("SetSpeakerConfig", D_SetSpeakerConfig), D("Initialize", D_Initialize),
    B("QueryInterface", B_QueryInterface), B("AddRef", B_AddRef), B("Release", B_Release), B("GetCaps", B_GetCaps),
    B("GetCurrentPosition", B_GetCurrentPosition), B("GetFormat", B_GetFormat), B("GetVolume", B_GetVolume),
    B("GetPan", B_GetPan), B("GetFrequency", B_GetFrequency), B("GetStatus", B_GetStatus), B("Initialize", B_Initialize),
    B("Lock", B_Lock), B("Play", B_Play), B("SetCurrentPosition", B_SetCurrentPosition), B("SetFormat", B_SetFormat),
    B("SetVolume", B_SetVolume), B("SetPan", B_SetPan), B("SetFrequency", B_SetFrequency), B("Stop", B_Stop),
    B("Unlock", B_Unlock), B("Restore", B_Restore),
    { NULL, NULL, NULL },
};

void dsound_init(void)
{
    /* EVN_DSOUND=0: leave DirectSound out, so CE falls back to waveOut (as before 2026-12-01) */
    const char* e = getenv("EVN_DSOUND");
    if (e && *e == '0')
        return;
    thunk_register(DSOUND);
}

void dsound_mute(int on)
{
    if (!g_lock)
    {
        g_mute = on;
        return;
    }
    SDL_LockMutex(g_lock);
    g_mute = on;
    for (int i = 0; i < MAX_BUF; ++i)
        if (g_buf[i].used)
            apply_gain(&g_buf[i]);
    SDL_UnlockMutex(g_lock);
}
