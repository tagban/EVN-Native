/* Music: the movies that are only sound (the game's .mp3 music, a TC's own), as QuickTime played
 * them (quicktime.c maps the Movie Toolbox's calls here).
 *
 * A file is decoded whole on a thread of its own into 16-bit stereo, 44.1 kHz, and an SDL audio
 * stream plays it from there, pulling as it goes, so the game's thread never waits on the decoder.
 * Decoding: AudioToolbox on Apple platforms (ExtAudioFile reads MP3, AAC, AIFF and WAV), Media
 * Foundation on Windows (mf_common.h), GStreamer on Linux when it's installed (gst_common.h).
 * Without a decoder music_open fails and the game goes on without music, as it does when its
 * music file is missing.
 *
 * The player's mute (wave_mute) and EVN_NOAUDIO silence it as they do the game's sounds. */
#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "music.h"
#include "runtime.h"
#include "vfile.h"

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#define HAVE_DECODER 1
#elif defined(_WIN32)
#include "mf_common.h"
#define HAVE_DECODER 1
#elif defined(__linux__)
#include "gst_common.h"
#define HAVE_DECODER 1
#endif

#define RATE 44100
#define MAX_TRACKS 4

typedef struct
{
    int used;
    char path[1024];
    SDL_Mutex* lock;
    int16_t* pcm;        /* decoded so far: frames of 2 samples */
    size_t frames, cap;  /* decoded, room */
    int decoded, failed; /* the decoder is finished; it couldn't read the file */
    size_t pos;          /* the next frame to play */
    int playing;
    float volume;        /* the game's, 0..1 */
    SDL_AudioStream* stream;
    SDL_Thread* thread;
    volatile int quit;
} Track;

static Track g_t[MAX_TRACKS];
static int g_muted;
#if HAVE_DECODER
static int g_audio = -1; /* SDL's audio started: 1, couldn't (or EVN_NOAUDIO): 0 */
#endif

static float gain(const Track* t) { return g_muted ? 0.0f : t->volume; }

#if HAVE_DECODER
/* n frames more of the decoded file (16-bit stereo); 0 when there's no room for them */
static int append(Track* t, const int16_t* pcm, size_t n)
{
    SDL_LockMutex(t->lock);
    if (t->frames + n > t->cap)
    {
        size_t cap = t->cap ? t->cap * 2 : (size_t)RATE * 60;
        while (cap < t->frames + n)
            cap *= 2;
        int16_t* p = (int16_t*)realloc(t->pcm, cap * 4);
        if (!p)
        {
            SDL_UnlockMutex(t->lock);
            return 0;
        }
        t->pcm = p, t->cap = cap;
    }
    memcpy(t->pcm + t->frames * 2, pcm, n * 4);
    t->frames += n;
    SDL_UnlockMutex(t->lock);
    return 1;
}
#endif

#if HAVE_DECODER && defined(__APPLE__)
/* a file AudioToolbox can't open by its path (one in a zip): read from memory */
typedef struct
{
    unsigned char* d;
    size_t n;
} MemFile;

static OSStatus mem_read(void* ud, SInt64 pos, UInt32 want, void* buf, UInt32* got)
{
    MemFile* m = (MemFile*)ud;
    size_t left = pos >= 0 && (size_t)pos < m->n ? m->n - (size_t)pos : 0;
    *got = want < left ? want : (UInt32)left;
    memcpy(buf, m->d + (pos >= 0 ? pos : 0), *got);
    return noErr;
}

static SInt64 mem_size(void* ud) { return (SInt64)((MemFile*)ud)->n; }

static int SDLCALL decode(void* arg)
{
    Track* t = (Track*)arg;
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)t->path, (CFIndex)strlen(t->path), false);
    ExtAudioFileRef f = NULL;
    OSStatus e = url ? ExtAudioFileOpenURL(url, &f) : -1;
    if (url)
        CFRelease(url);
    MemFile mem = { 0 };
    AudioFileID af = NULL;
    if (e && (mem.d = vf_load(t->path, &mem.n)) != NULL)
    {
        size_t l = strlen(t->path);
        AudioFileTypeID hint = l > 4 && !SDL_strcasecmp(t->path + l - 4, ".mp3") ? kAudioFileMP3Type : 0;
        e = AudioFileOpenWithCallbacks(&mem, mem_read, NULL, mem_size, NULL, hint, &af);
        if (!e)
            e = ExtAudioFileWrapAudioFileID(af, false, &f);
    }
    AudioStreamBasicDescription out = { 0 };
    out.mSampleRate = RATE;
    out.mFormatID = kAudioFormatLinearPCM;
    out.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    out.mChannelsPerFrame = 2;
    out.mBitsPerChannel = 16;
    out.mBytesPerFrame = 4;
    out.mFramesPerPacket = 1;
    out.mBytesPerPacket = 4;
    if (!e)
        e = ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof out, &out);
    if (e)
    {
        rt_log("[music] cannot read %s (%d)\n", t->path, (int)e);
        SDL_LockMutex(t->lock);
        t->failed = t->decoded = 1;
        SDL_UnlockMutex(t->lock);
        if (f)
            ExtAudioFileDispose(f);
        if (af)
            AudioFileClose(af);
        free(mem.d);
        return 0;
    }
    enum { CHUNK = 8192 };
    int16_t buf[CHUNK * 2];
    while (!t->quit)
    {
        AudioBufferList bl;
        bl.mNumberBuffers = 1;
        bl.mBuffers[0].mNumberChannels = 2;
        bl.mBuffers[0].mDataByteSize = sizeof buf;
        bl.mBuffers[0].mData = buf;
        UInt32 n = CHUNK;
        if (ExtAudioFileRead(f, &n, &bl) || !n || !append(t, buf, n))
            break;
    }
    ExtAudioFileDispose(f);
    if (af)
        AudioFileClose(af);
    free(mem.d);
    SDL_LockMutex(t->lock);
    t->decoded = 1;
    SDL_UnlockMutex(t->lock);
    rt_log("[music] %s: %.1f s\n", t->path, (double)t->frames / RATE);
    return 0;
}
#elif HAVE_DECODER && defined(_WIN32)
/* Media Foundation (mf_common.h): 16-bit PCM at the file's own rate and channels, made 44.1 kHz
 * stereo by an SDL audio stream */
static int SDLCALL decode(void* arg)
{
    Track* t = (Track*)arg;
    const DWORD AUDIO = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    MfFile file;
    memset(&file, 0, sizeof file);
    IMFSourceReader* r = NULL;
    IMFMediaType* want = NULL;
    IMFMediaType* got = NULL;
    SDL_AudioStream* conv = NULL;
    HRESULT hr = E_FAIL;
    if (mf_start() && mf_file(t->path, &file) && SUCCEEDED(hr = MFCreateSourceReaderFromURL(file.wide, NULL, &r)))
    {
        IMFSourceReader_SetStreamSelection(r, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        hr = IMFSourceReader_SetStreamSelection(r, AUDIO, TRUE);
        if (SUCCEEDED(hr) && SUCCEEDED(hr = MFCreateMediaType(&want)))
        {
            IMFMediaType_SetGUID(want, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
            IMFMediaType_SetGUID(want, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
            IMFMediaType_SetUINT32(want, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            hr = IMFSourceReader_SetCurrentMediaType(r, AUDIO, NULL, want);
        }
        if (SUCCEEDED(hr) && SUCCEEDED(hr = IMFSourceReader_GetCurrentMediaType(r, AUDIO, &got)))
        {
            UINT32 rate = 0, chans = 0;
            IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_NUM_CHANNELS, &chans);
            SDL_AudioSpec from = { SDL_AUDIO_S16, (int)chans, (int)rate }, to = { SDL_AUDIO_S16, 2, RATE };
            conv = rate && chans ? SDL_CreateAudioStream(&from, &to) : NULL;
            if (!conv)
                hr = E_FAIL;
        }
    }
    if (FAILED(hr))
    {
        rt_log("[music] cannot read %s (%08lx)\n", t->path, (unsigned long)hr);
        SDL_LockMutex(t->lock);
        t->failed = t->decoded = 1;
        SDL_UnlockMutex(t->lock);
    }
    else
    {
        enum { CHUNK = 8192 };
        int16_t buf[CHUNK * 2];
        for (int more = 1; more && !t->quit;)
        {
            DWORD flags = 0;
            IMFSample* sample = NULL;
            if (FAILED(IMFSourceReader_ReadSample(r, AUDIO, 0, NULL, &flags, NULL, &sample)) ||
                (flags & MF_SOURCE_READERF_ENDOFSTREAM))
                more = 0;
            IMFMediaBuffer* b = NULL;
            if (sample && SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &b)))
            {
                BYTE* p = NULL;
                DWORD len = 0;
                if (SUCCEEDED(IMFMediaBuffer_Lock(b, &p, NULL, &len)))
                {
                    SDL_PutAudioStreamData(conv, p, (int)len);
                    IMFMediaBuffer_Unlock(b);
                }
                IMFMediaBuffer_Release(b);
            }
            if (sample)
                IMFSample_Release(sample);
            if (!more)
                SDL_FlushAudioStream(conv);
            for (int n; (n = SDL_GetAudioStreamData(conv, buf, (int)sizeof buf)) > 0;)
                if (!append(t, buf, (size_t)n / 4))
                {
                    more = 0;
                    break;
                }
        }
        SDL_LockMutex(t->lock);
        t->decoded = 1;
        SDL_UnlockMutex(t->lock);
        rt_log("[music] %s: %.1f s\n", t->path, (double)t->frames / RATE);
    }
    if (conv)
        SDL_DestroyAudioStream(conv);
    if (got)
        IMFMediaType_Release(got);
    if (want)
        IMFMediaType_Release(want);
    if (r)
        IMFSourceReader_Release(r);
    mf_file_done(&file);
    return 0;
}
#elif HAVE_DECODER && defined(__linux__)
/* GStreamer (gst_common.h): decoded, made stereo and resampled to 44.1 kHz by its own elements */
static int put(void* ctx, const int16_t* pcm, size_t frames) { return append((Track*)ctx, pcm, frames); }

static int SDLCALL decode(void* arg)
{
    Track* t = (Track*)arg;
    char why[300] = "";
    int ok = gst_audio(t->path, RATE, put, t, &t->quit, why, sizeof why);
    if (!ok)
        rt_log("[music] cannot read %s: %s\n", t->path, why);
    SDL_LockMutex(t->lock);
    t->decoded = 1;
    t->failed = !ok;
    SDL_UnlockMutex(t->lock);
    if (ok)
        rt_log("[music] %s: %.1f s\n", t->path, (double)t->frames / RATE);
    return 0;
}
#endif

/* the stream asks for more: what's decoded from pos on; silence while the decoder catches up */
static void SDLCALL feed(void* arg, SDL_AudioStream* s, int want, int total)
{
    (void)total;
    Track* t = (Track*)arg;
    SDL_LockMutex(t->lock);
    if (t->playing)
    {
        size_t frames = (size_t)want / 4, have = t->pos < t->frames ? t->frames - t->pos : 0;
        if (have > frames)
            have = frames;
        if (have)
        {
            SDL_PutAudioStreamData(s, t->pcm + t->pos * 2, (int)(have * 4));
            t->pos += have;
        }
        else if (t->decoded) /* the end: QuickTime's movie stops there */
            t->playing = 0;
    }
    SDL_UnlockMutex(t->lock);
}

int music_open(const char* host_path)
{
#if HAVE_DECODER
    int i = 0;
    while (i < MAX_TRACKS && g_t[i].used)
        ++i;
    if (i == MAX_TRACKS)
        return 0;
    Track* t = &g_t[i];
    memset(t, 0, sizeof *t);
    t->used = 1, t->volume = 1.0f;
    SDL_strlcpy(t->path, host_path, sizeof t->path);
    t->lock = SDL_CreateMutex();
    if (g_audio < 0)
    {
        const char* off = getenv("EVN_NOAUDIO");
        g_audio = !(off && *off && *off != '0') && SDL_InitSubSystem(SDL_INIT_AUDIO);
    }
    if (g_audio)
    {
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, RATE };
        t->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, t);
        if (t->stream)
        {
            SDL_SetAudioStreamGain(t->stream, gain(t));
            SDL_ResumeAudioStreamDevice(t->stream);
        }
        else
            rt_log("[music] SDL_OpenAudioDeviceStream: %s (music plays in silence)\n", SDL_GetError());
    }
    t->thread = SDL_CreateThread(decode, "music", t);
    rt_log("[music] %s opened\n", host_path);
    return i + 1;
#else
    (void)host_path;
    static int said;
    if (!said++)
        rt_log("[music] no decoder on this platform yet: no music\n");
    return 0;
#endif
}

static Track* get(int id) { return id >= 1 && id <= MAX_TRACKS && g_t[id - 1].used ? &g_t[id - 1] : NULL; }

/* With no audio device the track still keeps time, so the game sees it end: the position moves at
 * the real rate while playing (music_done looks at the clock). */
static uint64_t g_silent_ns[MAX_TRACKS];
static void silent_advance(Track* t)
{
    if (t->stream || !t->playing)
        return;
    int i = (int)(t - g_t);
    uint64_t now = SDL_GetTicksNS();
    if (g_silent_ns[i])
    {
        size_t adv = (size_t)((now - g_silent_ns[i]) * RATE / 1000000000ull);
        t->pos = t->pos + adv < t->frames ? t->pos + adv : t->frames;
        if (t->decoded && t->pos >= t->frames)
            t->playing = 0;
    }
    g_silent_ns[i] = now;
}

void music_start(int id)
{
    Track* t = get(id);
    if (!t)
        return;
    SDL_LockMutex(t->lock);
    t->playing = 1;
    g_silent_ns[id - 1] = 0;
    SDL_UnlockMutex(t->lock);
}

void music_stop(int id)
{
    Track* t = get(id);
    if (!t)
        return;
    SDL_LockMutex(t->lock);
    silent_advance(t);
    t->playing = 0;
    SDL_UnlockMutex(t->lock);
    if (t->stream)
        SDL_ClearAudioStream(t->stream);
}

void music_rewind(int id)
{
    Track* t = get(id);
    if (!t)
        return;
    SDL_LockMutex(t->lock);
    t->pos = 0;
    g_silent_ns[id - 1] = 0;
    SDL_UnlockMutex(t->lock);
    if (t->stream)
        SDL_ClearAudioStream(t->stream);
}

int music_done(int id)
{
    Track* t = get(id);
    if (!t)
        return 1;
    SDL_LockMutex(t->lock);
    silent_advance(t);
    int done = t->failed || (t->decoded && t->pos >= t->frames);
    SDL_UnlockMutex(t->lock);
    return done;
}

void music_volume(int id, float v)
{
    Track* t = get(id);
    if (!t)
        return;
    t->volume = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    if (t->stream)
        SDL_SetAudioStreamGain(t->stream, gain(t));
}

void music_close(int id)
{
    Track* t = get(id);
    if (!t)
        return;
    t->quit = 1;
    if (t->thread)
        SDL_WaitThread(t->thread, NULL);
    if (t->stream)
        SDL_DestroyAudioStream(t->stream);
    SDL_DestroyMutex(t->lock);
    free(t->pcm);
    memset(t, 0, sizeof *t);
}

void music_mute(int on)
{
    g_muted = on;
    for (int i = 0; i < MAX_TRACKS; ++i)
        if (g_t[i].used && g_t[i].stream)
            SDL_SetAudioStreamGain(g_t[i].stream, gain(&g_t[i]));
}
