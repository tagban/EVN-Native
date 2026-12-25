/* USER32 and WINMM on SDL3 (user32.c). */
#pragma once

#include <stdint.h>

void user32_init(void);
/* An SDL_Window already open (host64's sign-in screen, the graphics back end already on it) for
 * the game's first top-level window to take over instead of opening one: one window, start to end. */
void user32_adopt_window(void* sdl_window);
/* A full-screen device (D3D8 Windowed = FALSE) on hwnd: its window covers the display, in the
 * desktop's own mode. */
void user32_set_fullscreen(uint32_t hwnd, int on);
/* The SDL_Window behind a guest HWND (for the graphics layer), or NULL. */
void* user32_sdl_window(uint32_t hwnd);
/* A window's client size (unchanged if hwnd is not ours); the desktop's mode. */
void user32_client_size(uint32_t hwnd, uint32_t* w, uint32_t* h);
/* Where its client area is on the screen (ClientToScreen of 0, 0); unchanged if hwnd is not ours. */
void user32_client_origin(uint32_t hwnd, int32_t* x, int32_t* y);
/* The window was painted (BeginPaint, ValidateRect): InvalidateRect may post WM_PAINT again. */
void user32_validate(uint32_t hwnd);
/* Its size as shown: the client size, unless the player made it full screen or resized it (the
 * game still draws at the client size, stretched). */
void user32_shown_size(uint32_t hwnd, uint32_t* w, uint32_t* h);
/* The player's window or full screen, over what the game set up: 0 a window, 1 full screen (the
 * desktop's mode), 2 the other of the two. Done by the next message pump; any thread. */
void user32_request_display(int mode);
/* A finished frame (0x00RRGGBB, w x h) for the main window: drawn into it, letterboxed, the mouse
 * mapped back to the frame's pixels. */
void user32_present(const uint32_t* px, int w, int h);
/* present.c's headless path: takes the frame (clock + pixel buffer) without drawing to the window */
void user32_frame_headless(const uint32_t* px, int w, int h);
/* how scripted input's "shot" (EVN_INPUT) writes a PNG */
extern int (*user32_save_png)(const char* path, const uint32_t* px, int w, int h);
/* The shell (shell.c): what user32_present gets is a canvas, the game's picture at
 * user32_set_frame_rect in it. user32_reserve_width takes that much off the screen the game is told
 * of (the canvas is that much wider); user32_screen_size is the whole screen. user32_canvas_mouse
 * sees the mouse first, in canvas pixels (what: 0 move, 1 down, 2 up): 1 when it took it, and the
 * game must not see it. */
void user32_reserve_width(int w);
void user32_screen_size(uint32_t* w, uint32_t* h);
/* the canvas's width beyond the game's screen: the reserved width and the columns cut off it to
 * make the game's width a multiple of 4 */
int user32_canvas_extra(void);
void user32_set_frame_rect(int x, int y, int w, int h);
extern int (*user32_canvas_mouse)(int what, int x, int y, int button);
/* The host's steering (shell.c's mouse steering): hold or let go of VK_LEFT / VK_RIGHT while the
 * cursor rests in the canvas' edge bands during flight. Overlaid over the key state the game polls
 * (GetKeyState, GetAsyncKeyState, GetKeyboardState), like input_steer's DIK overlay. */
void user32_steer(int left, int right);
/* 1 while the shell holds the input (a panel of its up): typing and the wheel are not the game's */
extern int (*user32_input_held)(void);
/* at each pump of the game's messages, on its thread (ddraw: a frame held back, shown) */
extern void (*user32_pump_hook)(void);
/* the pump, for a panel of the shell's while the game waits (its own messages queue up) */
void user32_pump_once(void);
/* whether the game's window is full screen now */
int user32_is_fullscreen(void);
/* a key (an SDL scancode) pressed for the game, let go 100 ms later */
void user32_tap_key(int scancode);
/* the system's cursor shown while the pointer is over what the shell draws (its buttons, the side
 * panel, the margins, a panel), where the game's own cursor is covered or not drawn; 0: as the game
 * has it (ShowCursor) */
void user32_shell_cursor(int on);
/* pixels to a point on the main display (2 on a Retina screen, 1 elsewhere) */
float user32_display_density(void);
/* the zoom, set before the game asks the screen's size: the screen's pixels to one of the game's
 * (0: the screen's own density, so the game is given the screen's points; 1: every pixel). Windows
 * always draw at the screen's pixels, the game's picture enlarged to them. */
void user32_set_zoom(float z);
float user32_zoom(void);
/* a full-screen game shown in a window instead (the launcher's Display choice) */
void user32_set_windowed(int on);
int user32_is_windowed(void);
/* told when the player switches between full screen and a window (Cmd+F, Settings) */
extern void (*user32_on_display)(int full);
void user32_desktop_mode(uint32_t* w, uint32_t* h, uint32_t* hz);
/* --ui-aspect: the game's screen-space draws (its interface) keep width / height = aspect, centered
 * in a wider window, and the mouse is mapped to match. 0 (the default) is off. */
void user32_set_ui_aspect(float aspect);
/* The window size the player last gave (points; 0 x 0: the game's): a framed window opens at it, at
 * the game's shape. */
void user32_set_window_size(int w, int h);
/* Asked when the player closes the window (its close button, Cmd+Q, the Dock's Quit): 1 when the host
 * took it (a logout begun, so the server hears the player leave), and the run goes on; 0 ends it now. */
void user32_set_close_handler(int (*fn)(void));
/* The fraction of hwnd's width the interface keeps: 1 when off, or the window is not wider. */
float user32_ui_squeeze(uint32_t hwnd);
/* Set by the graphics layer: whether the interface covers this point of the window (0..1 across
 * and down), as drawn last frame. The mouse is unsqueezed only there. */
extern int (*user32_ui_hit)(float fx, float fy);
/* 1 when the game was last given the cursor as it is (over the world), 0 unsqueezed */
int user32_mouse_raw(void);
/* where the game was last given the cursor, 0..1 of its window across and down */
void user32_mouse_given(float* fx, float* fy);
/* Set by the host: sees every key (SDL scancode, SDL modifiers, down) before the game does, and
 * returns 1 to keep it from the game (host64's hotkeys). */
extern int (*user32_key_hook)(int scancode, int mods, int down);
