/* Checks fonts.c's lookup: which face each name gets.
 *
 *   build/fonts_test <folder>
 *
 * <folder> stands for the game folder and is set up by the test: a font in Nova Plug-ins, at
 * depth, is copied there from macOS (Trattatello), and so are CE's Geneva.ttf and Charcoal.ttf if
 * EVN_CE_FONTS names the folder that has them. macOS only, for the installed fonts it names. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fonts.h"

static const char* g_root;

void rt_log(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

/* "C:\EV Nova\<rest>" is <root>/<rest> */
int vfs_host_path(const char* guest, char* host, size_t n)
{
    const char* pre = "C:\\EV Nova";
    if (strncmp(guest, pre, strlen(pre)))
        return 0;
    snprintf(host, n, "%s%s", g_root, guest + strlen(pre));
    for (char* p = host; *p; ++p)
        if (*p == '\\')
            *p = '/';
    return 1;
}

static int g_fail;

static void expect(const char* names, int bold, const char* face, int synth)
{
    int s = -1;
    GFace* g = font_face(names, bold, &s);
    int ok = !strcmp(g->name, face) && s == synth;
    printf("%s  \"%s\"%s -> %s%s\n", ok ? "ok  " : "FAIL", names, bold ? " bold" : "", g->name, s ? " (emboldened)" : "");
    if (!ok)
        printf("      expected %s%s\n", face, synth ? " (emboldened)" : ""), g_fail = 1;
}

static int list_family(const char* family, void* ctx)
{
    int* n = (int*)ctx;
    if (!strcmp(family, "Trattatello"))
        n[1] = 1;
    ++n[0];
    return 1;
}

int main(int argc, char** argv)
{
    if (argc < 2)
        return fprintf(stderr, "usage: fonts_test <folder>\n"), 2;
    g_root = argv[1];
    char cmd[2048];
    snprintf(cmd, sizeof cmd,
             "rm -rf '%s' && mkdir -p '%s/Nova Plug-ins/Some TC/fonts' '%s/Nova Files' && "
             "cp /System/Library/Fonts/Supplemental/Trattatello.ttf '%s/Nova Plug-ins/Some TC/fonts/'",
             g_root, g_root, g_root, g_root);
    if (system(cmd))
        return fprintf(stderr, "cannot set up %s\n", g_root), 2;
    int mac = getenv("EVN_MAC_FONTS") && strcmp(getenv("EVN_MAC_FONTS"), "0");
    if (mac)
    {
        snprintf(cmd, sizeof cmd, "cp '%s/Geneva.ttf' '%s/Charcoal.ttf' '%s/'", getenv("EVN_CE_FONTS"), getenv("EVN_CE_FONTS"), g_root);
        if (!getenv("EVN_CE_FONTS") || system(cmd))
            return fprintf(stderr, "EVN_MAC_FONTS needs EVN_CE_FONTS=<folder with Geneva.ttf>\n"), 2;
    }
    fonts_init("C:\\EV Nova");

    /* the classic names: the built-in fonts (or CE's with EVN_MAC_FONTS) */
    expect("Geneva", 0, mac ? "Geneva" : "DejaVu Sans", 0);
    expect("Geneva", 1, mac ? "Geneva" : "DejaVu Sans Bold", mac);
    expect("Charcoal", 0, mac ? "Charcoal" : "DejaVu Sans Condensed Bold", 0);
    expect("Times", 0, "Tinos", 0);
    expect("Times New Roman", 1, "Tinos Bold", 0);
    expect("Courier", 1, "DejaVu Sans Mono", 1);
    expect("Lucida_Grande", 0, "DejaVu Sans", 0);
    /* lists: the first name that finds something */
    expect("Charcoal,Lucida_Grande,Chicago", 0, mac ? "Charcoal" : "DejaVu Sans Condensed Bold", 0);
    expect("No Such Font, Palatino", 0, "Tinos", 0);
    /* a plug-in's own font, before an installed copy of it */
    expect("Trattatello", 0, "Trattatello", 0);
    /* installed on this computer */
    expect("Herculanum", 0, "Herculanum", 0);
    expect("Papyrus", 0, "Papyrus", 0);
    expect("Papyrus", 1, "Papyrus", 1);
    /* nothing: the default */
    expect("No Such Font", 0, "DejaVu Sans", 0);
    expect("", 1, "DejaVu Sans Bold", 0);

    int exists = font_exists("trattatello") && font_exists("Geneva") && !font_exists("No Such Font");
    printf("%s  font_exists\n", exists ? "ok  " : "FAIL");
    g_fail |= !exists;
    int n[2] = { 0, 0 };
    font_families(list_family, n);
    printf("%s  font_families: %d, the plug-in's among them\n", n[1] ? "ok  " : "FAIL", n[0]);
    g_fail |= !n[1];
    return g_fail;
}
