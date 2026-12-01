/* Images in the guest window: mapped by our own loader. EV Nova.exe goes at its preferred base
 * 0x400000 (it has no relocations); a second module would be mapped elsewhere and relocated (its
 * translation reads its own delta). */
#pragma once

#include <stdint.h>

#include "runtime.h"

/* Maps the game's exe, checks the build, and points every import at a thunk. Returns 1 on
 * success; the reason is logged otherwise. */
int pe_load(const char* retail_path);
/* The same for a second module, at load_base, relocated; registers it with the runtime. */
int pe_load_module(const char* retail_path, const RtModule* m, uint32_t load_base);
/* Runs the image's TLS callbacks with a DLL_* reason (1 process attach, 2 thread attach, 3 thread
 * detach, 0 process detach), on this thread. */
void pe_tls_callbacks(uint32_t reason);
/* Points the image's import of dll!name at value instead of a thunk: for imported data (msvcrt's
 * _iob), which the guest reads rather than calls. The number of slots set. */
int pe_bind_import(uint32_t base, const char* dll, const char* name, uint32_t value);
/* An export of the mapped image at base (pe_export: FFXiMain's), or 0. */
uint32_t pe_export_at(uint32_t base, const char* name);
uint32_t pe_export(const char* name);
/* A resource of the image at base, by integer type and name (any language): its guest address
 * and size, or 0. */
uint32_t pe_resource(uint32_t base, uint32_t type, uint32_t name, uint32_t* size);
/* FindResource's lookup: type and name as Win32 passes them (integer ids, "#n", or ANSI/UTF-16
 * strings). Returns the guest address of the IMAGE_RESOURCE_DATA_ENTRY (the HRSRC), or 0. */
uint32_t pe_find_resource(uint32_t base, uint32_t type, uint32_t name, int wide);
