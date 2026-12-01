/* Captain Hector, retired (prototype; PLAN.md "Captain Hector, retired").
 *
 * EV Nova's old shareware nag sent "Captain Hector, Shareware Enforcer" after unregistered pilots. The
 * engine builds her itself in përs slot 1023 and rolls for her once per system entry (0x46ac50); CE's
 * registration patches leave that roll at zero, so she never comes. Here she comes back as an ordinary
 * përs from the built-in plug-in (tools/hector.py), named "Captain Hector" with the subtitle below, and
 * thanks the people who made the game.
 *
 * The recompiler puts a hook at 0x46ac50 (--hooks hector=0x46ac50). Before the old roll runs (it does
 * nothing in CE), this one may spawn one of the plug-in's Hector përs through the game's own CreatePers
 * (0x4235c0), with a forced index, as CE's debug mode spawns Hannah Chick. A plug-in or TC that brings
 * its own Captain Hector makes tools/hector.py write nothing, so there is nothing here to spawn.
 *
 * EVN_HECTOR: off, always, or N (a 1-in-N chance per system entry; default HECTOR_CHANCE).
 * The addresses are CE r4's (meta/EV_Nova.ce-r4.meta.json's build). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gthread.h"

extern GuestFn rt_hook_hector; /* table.c, when translated with --hooks hector=0x46ac50 */

#define HECTOR_CHANCE 40
#define HECTOR_NAME "Captain Hector"
#define HECTOR_SUBTITLE "Shareware Enforcer (retired)"

#define G_SHIPS 0x5912a0u      /* -> 64 ship objects; [0] is the player's */
#define G_PERS 0x5912d4u       /* -> 1024 përs records (resource ID - 128) */
#define SHIP_SIZE 0xc948u
#define SHIP_ACTIVE 0xb8u      /* byte */
#define SHIP_PERS 0xc8d0u      /* int16 përs index, or -1 */
#define SHIP_SYSTEM 0x74u      /* int16, on the player's ship: the system it's in */
#define PERS_SIZE 0x794u
#define PERS_LIVE 0x620u       /* byte: loaded, not killed */
#define PERS_SHIP 0x0au        /* int16 ship index (ID - 128) */
#define PERS_NAME 0x624u       /* Pascal string */
#define PERS_SUBTITLE 0x743u   /* Pascal string */
#define FN_CREATE_PERS 0x4235c0u /* (system, flag, përs index or -1) -> ship slot or -1 */
#define ENGINE_HECTOR 1023

static uint32_t g_seed;

static uint32_t next_rand(void)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}

/* a Pascal string in guest memory equals s */
static int pstr_is(uint32_t a, const char* s)
{
    size_t n = strlen(s);
    return rd8(a) == n && memcmp(GUEST_PTR(a + 1), s, n) == 0;
}

static void hector_hook(Guest* g)
{
    (void)g;
    static int calls, last = -1;
    const char* mode = getenv("EVN_HECTOR");
    if (mode && strcmp(mode, "off") == 0)
        return;
    int chance = mode && strcmp(mode, "always") == 0 ? 1 : (mode && atoi(mode) > 0 ? atoi(mode) : HECTOR_CHANCE);
    uint32_t ships = rd32(G_SHIPS), pers = rd32(G_PERS);
    if (!ships || !pers)
        return;
    if (calls++ == 0)
        fprintf(stderr, "hector: the engine's own Shareware Enforcer would fly ship %d\n",
                (int16_t)rd16(pers + ENGINE_HECTOR * PERS_SIZE + PERS_SHIP) + 128);

    int ours[32], n = 0;
    for (int i = 0; i < 1022 && n < 32; ++i) {
        uint32_t r = pers + (uint32_t)i * PERS_SIZE;
        if (rd8(r + PERS_LIVE) && pstr_is(r + PERS_NAME, HECTOR_NAME) && pstr_is(r + PERS_SUBTITLE, HECTOR_SUBTITLE))
            ours[n++] = i;
    }
    if (n == 0)
        return;
    for (uint32_t k = 1; k < 64; ++k) { /* already here? */
        uint32_t s = ships + k * SHIP_SIZE;
        if (!rd8(s + SHIP_ACTIVE))
            continue;
        int16_t p = (int16_t)rd16(s + SHIP_PERS);
        for (int j = 0; j < n; ++j)
            if (p == ours[j])
                return;
    }
    if (next_rand() % (uint32_t)chance)
        return;
    int j = (int)(next_rand() % (uint32_t)n); /* a different visit from the last one */
    if (n > 1 && ours[j] == last)
        j = (j + 1 + (int)(next_rand() % (uint32_t)(n - 1))) % n;
    int pick = ours[j];
    int16_t sys = (int16_t)rd16(ships + SHIP_SYSTEM);
    uint32_t args[3] = {(uint32_t)(int32_t)sys, 0, (uint32_t)pick};
    int16_t slot = (int16_t)guest_call(FN_CREATE_PERS, 3, args);
    if (slot >= 0)
        last = pick;
    fprintf(stderr, "hector: system %d, përs %d (ID %d) -> ship slot %d\n", sys, pick, pick + 128, slot);
}

__attribute__((constructor)) static void hector_register(void)
{
    g_seed = (uint32_t)time(NULL) | 1u;
    rt_hook_hector = hector_hook;
}
