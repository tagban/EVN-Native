/* No overlay (a back end that has none yet, docs/OVERLAY.md phase 4): overlay.h as no-ops. */
#include "overlay.h"

void overlay_init(SDL_Window* window) { (void)window; }
void overlay_set_ini(const char* path) { (void)path; }
int overlay_event(const SDL_Event* e) { (void)e; return 0; }
int overlay_shown(void) { return 0; }
void overlay_note_present(int frame_w, int frame_h, int screen_w, int screen_h, int metalfx, float fps)
{
    (void)frame_w, (void)frame_h, (void)screen_w, (void)screen_h, (void)metalfx, (void)fps;
}
void overlay_build_frame(void) {}
void overlay_set_line_runner(int (*run)(const char* line)) { (void)run; }
void overlay_set_game_windows(void (*hide)(int log, int party, int target), const char* (*focus)(void)) { (void)hide, (void)focus; }
void overlay_set_nameplates_available(int yes) { (void)yes; }
void overlay_set_game_window_closer(int (*close)(const char* name8)) { (void)close; }
void overlay_set_settings_opener(void (*open)(void)) { (void)open; }
void overlay_set_log_placer(void (*place)(float x0, float y0, float x1, float y1)) { (void)place; }
void overlay_set_focus_cursor(int (*cursor)(void)) { (void)cursor; }
void overlay_fly_keys(int* up, int* down) { *up = *down = 0; }
void overlay_set_death_menu_hider(void (*hide)(int on)) { (void)hide; }
void overlay_set_focus_rect(int (*rect)(float* x, float* y, float* w, float* h), void (*place)(float x, float y)) { (void)rect, (void)place; }
int overlay_nameplates_wanted(void) { return 0; }
void overlay_nameplate(float x, float y, float z, const char* text, uint32_t color) { (void)x, (void)y, (void)z, (void)text, (void)color; }
int overlay_plate_points(float* xy, int max, int* token) { (void)xy, (void)max, (void)token; return 0; }
void overlay_plate_depths(int token, const float* depths, int n, float proj10, float proj14) { (void)token, (void)depths, (void)n, (void)proj10, (void)proj14; }

/* the Metal back end's part (overlay_metal.mm): nothing to draw (the tests' Metal build) */
void overlay_metal_init(void* device) { (void)device; }
void overlay_metal_draw(void* command_buffer, void* encoder, void* pass) { (void)command_buffer, (void)encoder, (void)pass; }
