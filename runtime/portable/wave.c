/* WINMM's waveOut on an SDL3 audio stream: EV Nova's sound effects when there is no DirectSound
 * (it tries DirectSoundCreate first). The game opens the wave mapper with CALLBACK_EVENT, prepares
 * headers, writes them, and waits on its event to refill the ones marked WHDR_DONE.
 *
 * A header's samples go into the stream when written; it is done once the device has taken them
 * (the stream has drained past its end). A small host thread checks every few milliseconds, marks
 * finished headers and signals the event. With no audio device - or EVN_NOAUDIO=1, for headless
 * runs - the same happens at the rate the format plays at, in silence. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evn.h"
#include "k32.h"
#include "music.h"
#include "gthread.h"
#include "kobj.h"
#include "thunk.h"

#define MMSYSERR_NOERROR 0u
#define MMSYSERR_BADDEVICEID 2u
#define MMSYSERR_INVALHANDLE 5u
#define MMSYSERR_INVALPARAM 11u
#define WAVERR_BADFORMAT 32u
#define WAVERR_STILLPLAYING 33u
#define WAVERR_UNPREPARED 34u

#define WHDR_DONE 0x1u
#define WHDR_PREPARED 0x2u
#define WHDR_INQUEUE 0x10u

#define CALLBACK_TYPEMASK 0x70000u
#define CALLBACK_EVENT 0x50000u
#define WAVE_FORMAT_QUERY 0x1u

#define HANDLE_BASE 0x00057A00u
#define MAX_DEV 4
#define MAX_QUEUE 128

typedef struct WaveOut
{
    int used;
    uint32_t cb, inst, flags;
    int rate, channels, bits;
    uint32_t avg; /* bytes a second */
    SDL_AudioStream* stream;
    uint32_t q_hdr[MAX_QUEUE];
    uint64_t q_end[MAX_QUEUE]; /* the byte count at which each queued header has played */
    int q_head, q_n;
    uint64_t put;    /* bytes written */
    uint64_t played; /* without a device: bytes "played" by the clock */
    uint64_t last_ns;
    uint32_t volume;
} WaveOut;

static WaveOut g_wo[MAX_DEV];
static SDL_Mutex* g_lock;
static SDL_Thread* g_thread;
static int g_audio = -1; /* SDL audio up: 1, not available: 0, not tried: -1 */
static int g_mute;      /* wave_mute: the player's, over the game's volume */

static float gain_of(uint32_t volume)
{
    return g_mute ? 0.0f : (float)((volume & 0xFFFF) + (volume >> 16)) / (2.0f * 65535.0f);
}

static WaveOut* dev(uint32_t h)
{
    uint32_t i = h - HANDLE_BASE;
    return i < MAX_DEV && g_wo[i].used ? &g_wo[i] : NULL;
}

static void notify(WaveOut* w)
{
    if ((w->flags & CALLBACK_TYPEMASK) == CALLBACK_EVENT)
        k_event_set(w->cb, 1);
    else if (w->flags & CALLBACK_TYPEMASK)
    {
        static int once;
        if (!once++)
            rt_log("[wave] callback type %x: not delivered\n", w->flags & CALLBACK_TYPEMASK);
    }
}

/* the bytes the device has taken; with the lock held */
static uint64_t consumed(WaveOut* w)
{
    if (w->stream)
    {
        int q = SDL_GetAudioStreamQueued(w->stream);
        return q < 0 ? w->put : w->put - (uint64_t)q;
    }
    uint64_t now = SDL_GetTicksNS();
    if (w->q_n)
        w->played += (now - w->last_ns) * w->avg / 1000000000ull;
    w->last_ns = now;
    if (w->played > w->put || !w->q_n)
        w->played = w->put;
    return w->played;
}

/* finished headers marked done and the game told; with the lock held */
static void retire(WaveOut* w, int all)
{
    uint64_t c = all ? ~0ull : consumed(w);
    int any = 0;
    while (w->q_n && w->q_end[w->q_head] <= c)
    {
        uint32_t h = w->q_hdr[w->q_head];
        wr32(h + 16, (rd32(h + 16) | WHDR_DONE) & ~WHDR_INQUEUE);
        w->q_head = (w->q_head + 1) % MAX_QUEUE;
        w->q_n--;
        any = 1;
    }
    if (any)
        notify(w);
}

static int pump(void* unused)
{
    (void)unused;
    for (;;)
    {
        SDL_LockMutex(g_lock);
        for (int i = 0; i < MAX_DEV; ++i)
            if (g_wo[i].used)
                retire(&g_wo[i], 0);
        SDL_UnlockMutex(g_lock);
        SDL_Delay(4);
    }
    return 0;
}

static int format_ok(uint32_t fmt)
{
    int tag = rd16(fmt), ch = rd16(fmt + 2), bits = rd16(fmt + 14);
    return tag == 1 && (ch == 1 || ch == 2) && (bits == 8 || bits == 16) && rd32(fmt + 4) >= 4000;
}

static void sh_waveOutGetNumDevs(Guest* g) { RET(1, 0); }

/* waveOutGetDevCapsA(device, WAVEOUTCAPSA*, size) */
static void sh_waveOutGetDevCapsA(Guest* g)
{
    uint32_t c = ARG(1);
    if (!c || ARG(2) < 52)
        RET(MMSYSERR_INVALPARAM, 3);
    memset(GUEST_PTR(c), 0, 52);
    wr16(c, 1), wr16(c + 2, 2), wr32(c + 4, 0x0500);
    strcpy((char*)GUEST_PTR(c + 8), "EV Nova sound");
    wr32(c + 40, 0xFFFu); /* every 11/22/44 kHz PCM format */
    wr16(c + 44, 2);
    wr32(c + 48, 0x4u | 0x8u); /* WAVECAPS_VOLUME | LRVOLUME */
    RET(MMSYSERR_NOERROR, 3);
}

/* waveOutOpen(&hwo, device, WAVEFORMATEX*, callback, instance, flags) */
static void sh_waveOutOpen(Guest* g)
{
    uint32_t fmt = ARG(2), flags = ARG(5);
    if (ARG(1) != 0 && ARG(1) != 0xFFFFFFFFu)
        RET(MMSYSERR_BADDEVICEID, 6);
    if (!fmt || !format_ok(fmt))
        RET(WAVERR_BADFORMAT, 6);
    if (flags & WAVE_FORMAT_QUERY)
        RET(MMSYSERR_NOERROR, 6);
    if (!g_lock)
    {
        g_lock = SDL_CreateMutex();
        g_thread = SDL_CreateThread(pump, "waveOut", NULL);
    }
    if (g_audio < 0)
    {
        const char* off = getenv("EVN_NOAUDIO");
        g_audio = !(off && *off && *off != '0') && SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (!g_audio)
            rt_log("[wave] no audio device%s: sound plays in silence\n", off ? " (EVN_NOAUDIO)" : "");
    }
    SDL_LockMutex(g_lock);
    int i = 0;
    while (i < MAX_DEV && g_wo[i].used)
        ++i;
    if (i == MAX_DEV)
    {
        SDL_UnlockMutex(g_lock);
        RET(MMSYSERR_BADDEVICEID, 6);
    }
    WaveOut* w = &g_wo[i];
    memset(w, 0, sizeof *w);
    w->used = 1;
    w->cb = ARG(3), w->inst = ARG(4), w->flags = flags;
    w->channels = rd16(fmt + 2), w->rate = (int)rd32(fmt + 4), w->bits = rd16(fmt + 14);
    w->avg = (uint32_t)(w->rate * w->channels * w->bits / 8);
    w->volume = 0xFFFFFFFFu;
    w->last_ns = SDL_GetTicksNS();
    if (g_audio)
    {
        SDL_AudioSpec spec = { w->bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE, w->channels, w->rate };
        w->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (w->stream)
        {
            SDL_SetAudioStreamGain(w->stream, gain_of(w->volume));
            SDL_ResumeAudioStreamDevice(w->stream);
        }
        else
            rt_log("[wave] SDL_OpenAudioDeviceStream: %s (sound plays in silence)\n", SDL_GetError());
    }
    rt_log("[wave] open: %d Hz, %d bits, %d channels\n", w->rate, w->bits, w->channels);
    if (ARG(0))
        wr32(ARG(0), HANDLE_BASE + (uint32_t)i);
    notify(w); /* WOM_OPEN */
    SDL_UnlockMutex(g_lock);
    RET(MMSYSERR_NOERROR, 6);
}

/* waveOutPrepareHeader / waveOutUnprepareHeader(hwo, WAVEHDR*, size) */
static void sh_waveOutPrepareHeader(Guest* g)
{
    if (!dev(ARG(0)))
        RET(MMSYSERR_INVALHANDLE, 3);
    wr32(ARG(1) + 16, (rd32(ARG(1) + 16) | WHDR_PREPARED) & ~WHDR_DONE);
    RET(MMSYSERR_NOERROR, 3);
}

static void sh_waveOutUnprepareHeader(Guest* g)
{
    if (!dev(ARG(0)))
        RET(MMSYSERR_INVALHANDLE, 3);
    uint32_t f = rd32(ARG(1) + 16);
    if (f & WHDR_INQUEUE)
        RET(WAVERR_STILLPLAYING, 3);
    wr32(ARG(1) + 16, f & ~WHDR_PREPARED);
    RET(MMSYSERR_NOERROR, 3);
}

/* waveOutWrite(hwo, WAVEHDR*, size) */
static void sh_waveOutWrite(Guest* g)
{
    WaveOut* w = dev(ARG(0));
    uint32_t h = ARG(1);
    if (!w)
        RET(MMSYSERR_INVALHANDLE, 3);
    uint32_t f = rd32(h + 16);
    if (!(f & WHDR_PREPARED))
        RET(WAVERR_UNPREPARED, 3);
    if (f & WHDR_INQUEUE)
        RET(WAVERR_STILLPLAYING, 3);
    SDL_LockMutex(g_lock);
    if (w->q_n == MAX_QUEUE)
        retire(w, 1);
    uint32_t n = rd32(h + 4);
    wr32(h + 16, (f | WHDR_INQUEUE) & ~WHDR_DONE);
    if (w->stream && n)
        SDL_PutAudioStreamData(w->stream, GUEST_PTR(rd32(h)), (int)n);
    /* EVN_WAVE_DUMP=<file> (checking the game's mixer): everything written, as raw PCM in the
     * format logged at open, to measure sounds' lengths and pitch */
    static FILE* dump;
    static int dump_init;
    if (!dump_init)
    {
        dump_init = 1;
        const char* p = getenv("EVN_WAVE_DUMP");
        dump = p && *p ? fopen(p, "wb") : NULL;
    }
    if (dump && n)
    {
        /* each write's game time and what SDL still holds, to line sound up with the frames */
        rt_log("[wave] write %llu ms: %u bytes at %llu, %d queued\n", (unsigned long long)(k32_game_ns() / 1000000u), n,
            (unsigned long long)ftell(dump), w->stream ? SDL_GetAudioStreamQueued(w->stream) : -1);
        fwrite(GUEST_PTR(rd32(h)), 1, n, dump), fflush(dump);
    }
    if (!w->q_n)
        w->last_ns = SDL_GetTicksNS();
    w->put += n;
    int t = (w->q_head + w->q_n) % MAX_QUEUE;
    w->q_hdr[t] = h, w->q_end[t] = w->put;
    w->q_n++;
    SDL_UnlockMutex(g_lock);
    RET(MMSYSERR_NOERROR, 3);
}

/* waveOutReset(hwo): stops, every queued header done */
static void sh_waveOutReset(Guest* g)
{
    WaveOut* w = dev(ARG(0));
    if (!w)
        RET(MMSYSERR_INVALHANDLE, 1);
    SDL_LockMutex(g_lock);
    if (w->stream)
        SDL_ClearAudioStream(w->stream);
    w->played = w->put;
    retire(w, 1);
    SDL_UnlockMutex(g_lock);
    RET(MMSYSERR_NOERROR, 1);
}

static void sh_waveOutClose(Guest* g)
{
    WaveOut* w = dev(ARG(0));
    if (!w)
        RET(MMSYSERR_INVALHANDLE, 1);
    SDL_LockMutex(g_lock);
    if (w->q_n)
    {
        SDL_UnlockMutex(g_lock);
        RET(WAVERR_STILLPLAYING, 1);
    }
    if (w->stream)
        SDL_DestroyAudioStream(w->stream);
    notify(w); /* WOM_CLOSE */
    w->used = 0;
    SDL_UnlockMutex(g_lock);
    RET(MMSYSERR_NOERROR, 1);
}

/* waveOutGetVolume / waveOutSetVolume(hwo, volume): left in the low word, right in the high */
static void sh_waveOutGetVolume(Guest* g)
{
    WaveOut* w = dev(ARG(0));
    if (ARG(1))
        wr32(ARG(1), w ? w->volume : 0xFFFFFFFFu);
    RET(MMSYSERR_NOERROR, 2);
}

static void sh_waveOutSetVolume(Guest* g)
{
    WaveOut* w = dev(ARG(0));
    if (w)
    {
        w->volume = ARG(1);
        if (w->stream)
            SDL_SetAudioStreamGain(w->stream, gain_of(ARG(1)));
    }
    RET(MMSYSERR_NOERROR, 2);
}

static const ShimDef WAVE[] = {
    { "winmm.dll", "waveOutGetNumDevs", sh_waveOutGetNumDevs },
    { "winmm.dll", "waveOutGetDevCapsA", sh_waveOutGetDevCapsA },
    { "winmm.dll", "waveOutOpen", sh_waveOutOpen },
    { "winmm.dll", "waveOutPrepareHeader", sh_waveOutPrepareHeader },
    { "winmm.dll", "waveOutUnprepareHeader", sh_waveOutUnprepareHeader },
    { "winmm.dll", "waveOutWrite", sh_waveOutWrite },
    { "winmm.dll", "waveOutReset", sh_waveOutReset },
    { "winmm.dll", "waveOutClose", sh_waveOutClose },
    { "winmm.dll", "waveOutGetVolume", sh_waveOutGetVolume },
    { "winmm.dll", "waveOutSetVolume", sh_waveOutSetVolume },
    { NULL, NULL, NULL },
};

void wave_init(void) { thunk_register(WAVE); }

void wave_mute(int on)
{
    music_mute(on);
    dsound_mute(on);
    if (!g_lock)
    {
        g_mute = on;
        return;
    }
    SDL_LockMutex(g_lock);
    g_mute = on;
    for (int i = 0; i < MAX_DEV; ++i)
        if (g_wo[i].used && g_wo[i].stream)
            SDL_SetAudioStreamGain(g_wo[i].stream, gain_of(g_wo[i].volume));
    SDL_UnlockMutex(g_lock);
}
