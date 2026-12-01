/* Fonts by name (fonts.c): which font answers a face name the game asks for. gdi_text.c draws
 * with what comes back. */
#pragma once

#include "stb_truetype.h"

typedef struct GFace
{
    char name[64]; /* family and style, for logs */
    const unsigned char* data;
    stbtt_fontinfo info;
    int bold;  /* a bold face already: nothing to synthesize */
    int fixed; /* fixed pitch */
    int avg_units, max_units, units_per_em; /* OS/2 xAvgCharWidth, hhea advanceWidthMax, head unitsPerEm */
} GFace;

/* The face for a face name, or for a comma-separated list of names tried in turn. Never NULL
 * once fonts_init has run. *synth_bold is set when bold was asked for and the face is not. */
GFace* font_face(const char* names, int bold, int* synth_bold);

/* Whether a family name finds a font of its own, not the last-resort default (EnumFontFamilies). */
int font_exists(const char* family);

/* fn(family, ctx) for each family the game can name and get: the classic names and the fonts the
 * plug-ins bring. Stops when fn returns 0. */
void font_families(int (*fn)(const char* family, void* ctx), void* ctx);

/* Before fonts_init, with a TC (guest paths): its folder, and where its data is (its own Nova Files,
 * or the game's). Its plug-ins, data and top-level font files are searched instead of the game's. */
void fonts_use_tc(const char* tc_guest, const char* files_guest);
void fonts_init(const char* game_dir_guest);
