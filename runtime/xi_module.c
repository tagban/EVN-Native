/* The module's side of the game as a module (xi_game.h): compiled with the translation of one
 * build into a shared library that exports xi_game_module and nothing else (-fvisibility=hidden).
 * XI_GAME_BUILD names the build (the launcher passes the metadata's "build"); EV_HOOK_HECTOR says
 * the translation was made with --hooks hector=... */
#include "xi_game.h"

#include <stdlib.h>

#if defined(_WIN32)
#define XI_EXPORT __declspec(dllexport)
#else
#define XI_EXPORT __attribute__((visibility("default")))
#endif

#ifndef XI_GAME_BUILD
#define XI_GAME_BUILD "unknown"
#endif

/* the runtime's variables the translation reads (guest.h), kept here */
unsigned char* rt_guest_base;
uint32_t rt_reloc_delta;
volatile uint32_t rt_lock_contended;

static XiHostFns g_host;

void rt_call_indirect(Guest* g, uint32_t target) { g_host.call_indirect(g, target); }
void rt_fatal(Guest* g, uint32_t addr, const char* what)
{
    g_host.fatal(g, addr, what);
    abort(); /* the host's does not return */
}
void rt_cpuid(Guest* g) { g_host.cpuid(g); }
void rt_safepoint(void) { g_host.safepoint(); }

static void set_host(const XiHostFns* fns) { g_host = *fns; }

#ifdef EV_HOOK_HECTOR
extern GuestFn rt_hook_hector;
#endif

XI_EXPORT const XiGameModule xi_game_module = {
    XI_GAME_ABI,
    sizeof(XiGameModule),
    XI_GAME_BUILD,
    rt_table,
    &rt_table_count,
    rt_table_patch,
    &rt_image_base,
    &rt_image_timestamp,
    &rt_image_size,
    &rt_image_text_rva,
    &rt_image_text_size,
    &rt_image_pol1_rva,
    &rt_image_pol1_src_len,
    &rt_image_oep,
    &rt_image_reloc_rva,
    &rt_guest_base,
    &rt_reloc_delta,
    &rt_lock_contended,
    set_host,
#ifdef EV_HOOK_HECTOR
    &rt_hook_hector,
#else
    NULL,
#endif
};
