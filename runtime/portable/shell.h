/* The shell (shell.c): what the runtime adds to EV Nova, in the game's own style, around and over
 * its frames. The side panel on a wide screen, Settings and Controls, the plug-ins on the main menu. */
#pragma once

#include <stdint.h>

#include "runtime.h"

/* After user32_init and the game folder's mount (game_guest: where the game sees it), before the
 * game reads anything: mounts the edition's plug-ins and pilots, reads the game's look and the
 * player's settings, and takes the side panel's width off the screen the game is told of. argv:
 * to start the game again with other plug-ins. */
/* Windows has no exec: the game asks its host for a restart (new plug-ins) by ending with this code;
 * the host's watcher (boot.c) starts it again */
#define SHELL_RESTART_EXIT 75

void shell_init(const char* game_guest, int argc, char** argv);
/* At each Flip, on the game's thread: which screen is up, from the return addresses on its stack. */
void shell_flip(Guest* g);
/* 1 when the screen is one whose loop draws as fast as it can (the menu, space): its flips wait
 * for the display; 0 while loading, at the splash and in fades, where they don't */
int shell_paced(void);
/* A finished frame of the game's (0x00RRGGBB, w x h): the canvas around it, to the window. */
void shell_present(const uint32_t* px, int w, int h);
/* present.c's headless path: the frame's size for the shell's mouse geometry, nothing drawn */
void shell_headless(const uint32_t* px, int w, int h);
