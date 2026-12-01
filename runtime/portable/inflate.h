/* DEFLATE decoding (raw, as in a zip file's members). */
#pragma once

#include <stddef.h>

/* Decodes in into out, which has room for out_n bytes. The bytes written, or (size_t)-1 if the data
 * is damaged or doesn't fit. */
size_t inflate_raw(const void* in, size_t in_n, void* out, size_t out_n);
