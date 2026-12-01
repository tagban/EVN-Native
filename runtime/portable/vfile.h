/* Host files and folders, with zip files read in place: a .zip file is a folder, and its members are
 * the files and folders in it ("Plugins/Ares.zip/Ares/Ares.rez"). Inside a zip, files can only be
 * read. The runtime's file calls go through here (k32_io.c, vfs.c, the shell), so a plug-in or a TC
 * can stay zipped as it was downloaded.
 *
 * Members are decoded whole into memory when opened (stored or deflated; others fail) and kept a
 * while after they're closed, since Nova opens its files more than once. Mac zips' "__MACOSX"
 * folders and "._" files (resource forks in AppleDouble form) are not listed. */
#pragma once

#include "plat.h"

int vf_stat(const char* host, PlatStat* st);
/* Names match without case, as on Windows, also on a disk that tells cases apart: vf_* calls find
 * "nova files" as "Nova Files". vf_spell rewrites host as the disk spells it (1 when it changed);
 * with tail, the last part may be missing (a file or folder to make). For the plat_* calls. */
int vf_spell(char* host, size_t n, int tail);
/* the error of the last call that failed, as plat_error() gives it */
PlatError vf_error(void);

typedef struct VfDir VfDir;
VfDir* vf_dir_open(const char* host);
const char* vf_dir_next(VfDir* d); /* NULL at the end; "." and ".." aren't listed */
void vf_dir_close(VfDir* d);

typedef struct VfFile VfFile;
VfFile* vf_open(const char* host, int flags); /* PLAT_READ and the rest */
int64_t vf_read(VfFile* f, void* buf, uint32_t n);
int64_t vf_write(VfFile* f, const void* buf, uint32_t n);
int64_t vf_seek(VfFile* f, int64_t offset, int whence);
int64_t vf_size(VfFile* f);
int vf_truncate(VfFile* f);
int vf_flush(VfFile* f);
void vf_close(VfFile* f);

/* the whole file, malloc'd (NULL if it can't be read) */
unsigned char* vf_load(const char* host, size_t* size);
