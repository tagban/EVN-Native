/* The stand-ins written for EV Nova (the rest of the runtime comes from xivlegacy-launcher). Each
 * _init registers its shims; call them before pe_load. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* msvcrt.c: the C library CE's code imports. msvcrt_bind points its data imports (_iob,
 * __initenv) at guest memory and sets up the command line: after pe_load. */
void msvcrt_init(void);
void msvcrt_bind(const char* exe_guest_path);
/* printf's formatting with the arguments in guest memory (msvcrt.c); the full length, as vsnprintf */
size_t msvcrt_format(char* out, size_t n, uint32_t fmt, uint32_t args);

/* evn_misc.c: the rest of KERNEL32 (GetPrivateProfile* for ddraw.ini), ADVAPI32, SHELL32, COMCTL32,
 * comdlg32, cnc-ddraw's DDIsWindowed, and WSOCK32 (no network). */
void evn_misc_init(void);
/* An INI value the runtime gives instead of the file's (the shell's: ui_scale on a high-resolution
 * screen); NULL value removes it. evn_ini_get: what the game would read (the override, else the
 * file at the guest path, else NULL), into out. */
void evn_ini_override(const char* section, const char* key, const char* value);
int evn_ini_get(const char* file, const char* section, const char* key, char* out, size_t n);

/* quicktime.c: QuickTime.qts (theQuickTimeDispatcher and its selectors). */
void quicktime_init(void);

/* ddraw.c: DirectDraw in software (DirectDrawCreate, DirectDrawEnumerate(Ex)A and the COM objects
 * behind them). */
void ddraw_init(void);

/* present.c: where finished frames (0x00RRGGBB, w x h) go; PNG files on request (EVN_SHOT). */
void present_frame(const uint32_t* px, int w, int h);
int png_write(const char* path, const uint32_t* px, int w, int h);

/* wave.c: WINMM's waveOut on an SDL3 audio stream (EVN_NOAUDIO=1: silent, at the real rate). */
void wave_init(void);
/* dsound.c: DirectSound (DirectSoundCreate and its buffers), which CE prefers to waveOut;
 * EVN_DSOUND=0 leaves it out. dsound_mute: the player's mute, as wave_mute. */
void dsound_init(void);
void dsound_mute(int on);
/* the player's mute (the shell's Settings), over the game's own volume */
void wave_mute(int on);

/* gdiplus.c: the GDI+ calls Community Edition scales with. */
void gdiplus_init(void);
