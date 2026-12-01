/* Guest paths (R3): the guest always sees Windows paths ("C:\Program Files (x86)\PlayOnline\...",
 * relative paths, "FINAL FANTASY XI//FTABLE.DAT" with a doubled separator, "/" or "\"). vfs
 * keeps the guest's current directory itself - the host's is never consulted - normalises every
 * path to an absolute Windows form, and maps it to a host path through a mount table:
 *   Windows x64: no mounts needed; the normalised path is the host path.
 *   macOS: the player's copied install mounted where the retail installer put it, e.g.
 *          "C:\Program Files (x86)\PlayOnline" -> "/Users/x/Library/Application Support/FFXI/PlayOnline".
 * Guest strings are code page 1252 (k32.c); host paths are UTF-8. */
#pragma once

#include <stddef.h>

void vfs_init(const char* guest_cwd);
/* Adds a mapping: guest paths under guest_prefix live under host_prefix. Longest prefix wins. */
void vfs_mount(const char* guest_prefix, const char* host_prefix);
/* Mounts one entry into a guest folder: guest_dir\<host_name> is host_path, a file or a folder from
 * anywhere. The folder's listing (FindFirstFileA) shows it, beside what the folder holds on the host
 * (an entry of the same name there is hidden). An edition loads its plug-ins this way: each one it
 * chose, from wherever it is, mounted into an empty "Nova Plug-ins". */
void vfs_mount_entry(const char* guest_dir, const char* host_name, const char* host_path);
/* Calls fn with the name and host path of each mount directly inside a guest folder. */
void vfs_mounts_in(const char* guest_dir, void (*fn)(void* ctx, const char* name, const char* host), void* ctx);
/* A host name (UTF-8) in the guest's code page 1252; what 1252 lacks becomes '?'. */
void vfs_guest_name(const char* utf8, char* out, size_t n);

/* A guest folder's entries: what its host folder holds (a zip read as a folder, vfile.h), and the
 * mounts in it over a host entry of the same name; in name order without regard to case, as NTFS
 * lists a folder (and Nova loads plug-ins in), whatever order the host keeps. "." and ".." aren't
 * in it. The count (*out malloc'd: vfs_list_free), or -1 if there's no such folder. */
typedef struct
{
    char* name; /* the guest's (code page 1252) */
    char* host;
} VfsEnt;
int vfs_list(const char* guest_dir, VfsEnt** out);
void vfs_list_free(VfsEnt* e, int n);
/* NTFS's order: names compared in upper case */
int vfs_name_cmp(const char* a, const char* b);

/* The absolute, normalised guest form of a guest path (GetFullPathNameA). 0 if it does not fit. */
int vfs_full_path(const char* guest, char* out, size_t n);
/* 1 for a folder above a mount point that maps nowhere itself ("C:\", "C:\users" over
 * "C:\users\Player"): it exists, as on Windows, though nothing can be made in it. */
int vfs_is_mount_ancestor(const char* guest);
/* The host path for a guest path. 0 if it maps nowhere. */
int vfs_host_path(const char* guest, char* host, size_t n);
/* Another version of the game over the install at guest_game: its files (host_dir, as the
 * launcher keeps a version, any path under the install) replace the install's, after the DAT
 * overlays (which win). The number of files. */
unsigned vfs_set_version(const char* guest_game, const char* host_dir);

/* DAT overlays, as XIPivot does them: a host folder laid out like the install's ROM*\ and sound*\
 * folders. A guest path through "ROM<n>\" or "sound<n>\" whose rest is in an overlay opens the
 * overlay's file instead (the first overlay added wins); everything else is the install's.
 * Adds every file under the folder's rom* and sound* children, or, when it has none, under each
 * child folder's, in name order. Returns the number of files it adds (0 if none or no folder);
 * each child folder taken is reported through report(name, files), when given. */
unsigned vfs_add_overlay(const char* host_dir, void (*report)(const char* name, unsigned files));
/* The overlay's host file for a guest path, or 0 if no overlay has it. */
int vfs_overlay_path(const char* guest, char* host, size_t n);

const char* vfs_cwd(void);
/* Changes the guest's current directory (it must exist). */
int vfs_set_cwd(const char* guest);
