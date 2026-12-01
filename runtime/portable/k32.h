/* KERNEL32 shims (k32.c). game_dir: the FINAL FANTASY XI folder (GetModuleFileNameA on the game
 * module answers <game_dir>\FFXiMain.dll, as retail does); exe_path: what the host process is
 * called, as the guest sees it. */
#pragma once

void k32_init(const char* game_dir, const char* exe_path);
/* The arguments after the exe in GetCommandLine (call before the game starts). */
void k32_set_args(const char* args);
/* A translated module mapped besides FFXiMain (FFXi.dll): GetModuleHandleA, GetModuleFileNameA
 * and GetProcAddress answer for it. */
void k32_add_module(const char* name, uint32_t base);
/* Files, directories, synchronisation, threads, time (k32_io.c). */
/* the game's clock (GetTickCount, QueryPerformanceCounter, timeGetTime, Microseconds): the
 * monotonic clock less the time k32_clock_stop held it */
uint64_t k32_game_ns(void);
void k32_clock_stop(int on);
uint16_t k32_mac_char(uint8_t b); /* a Mac Roman byte as Unicode (the game's text) */
void k32_io_init(void);
void k32_misc_init(void); /* k32_misc.c */

/* The registry (reg.c): .reg files in `reg export` format, loaded in order, then the overlay the
 * game's own changes are saved to (may be NULL: changes stay in memory). */
void reg_init(const char* const* files, unsigned nfiles, const char* overlay);
/* A .reg loaded after the overlay, so its values win over what the game saved (a launcher's settings). */
void reg_load_final(const char* path);
/* ole32 / OLEAUT32 (ole.c): COM plumbing, CoCreateInstance of the translated modules' classes. */
void ole_init(void);
/* A COM class a translated module serves (DllGetClassObject of the module mapped at module_base). */
void ole_register_class(const uint8_t clsid[16], uint32_t module_base);
void ole_register_host_class(const uint8_t clsid[16], uint32_t (*create)(void));
void xaudio2_init(void);

/* A DWORD value by full path ("HKEY_LOCAL_MACHINE\SOFTWARE\..."), for the host; 1 if found. */
int reg_get_dword(const char* path, const char* name, uint32_t* out);
/* A string value, the same way (NUL-terminated, truncated to n). */
int reg_get_string(const char* path, const char* name, char* out, size_t n);
/* Sets a string value (REG_SZ), creating the key: what the host knows better than the imported file. */
void reg_set_string(const char* path, const char* name, const char* value);

/* xiv_k32.c: the KERNEL32 functions ffxivgame.exe needs beyond FFXI's. */
void xiv_k32_init(void);
/* xiv_misc.c: CRYPT32, WINTRUST and the other small DLLs ffxivgame.exe imports. */
void xiv_misc_init(void);
void xiv_patches_apply(void); /* xiv_misc.c: after pe_load */
void xiv_game_log_poll(void);  /* xiv_misc.c: each frame (EVN_GAMELOG) */
/* d3d9.c: Direct3D 9 (in progress). */
void d3d9_init(void);
void d3dx9_init(void);
void xiv_fiber_init(void);
void xiv_net_init(void);
