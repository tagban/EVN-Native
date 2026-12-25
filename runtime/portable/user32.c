/* USER32 and WINMM for 64-bit hosts (R3.1), on SDL3 (decided 2026-09-24: SDL3 for window, input
 * and audio). What FFXiMain uses, from the R3.0 boundary trace: one window class and one window
 * (a WS_POPUP "FFXiClass" window sized to the game's resolution), a PeekMessage/Dispatch loop with
 * MsgWaitForMultipleObjects, posted and thread messages, the keyboard state, cursors, a
 * low-level keyboard hook, and its own resources through LoadStringA.
 *
 * The window is an SDL window; SDL's events become the Win32 messages the game's window procedure
 * expects. SDL's video and event calls stay on the thread that created the window (macOS requires
 * the main thread, which is where GameStart runs FFXiMain's window code). Messages posted from
 * other guest threads go through a per-thread queue. */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "gthread.h"
#include "gwin.h"
#include "input.h"
#include "k32.h"
#include "kobj.h"
#include "pe.h"
#include "plat.h"
#include "thunk.h"
#include "user32.h"
#include "overlay.h"

int (*user32_key_hook)(int scancode, int mods, int down);

#define WM_CREATE 0x0001
#define WM_DESTROY 0x0002
#define WM_MOVE 0x0003
#define WM_SIZE 0x0005
#define WM_ACTIVATE 0x0006
#define WM_SETFOCUS 0x0007
#define WM_KILLFOCUS 0x0008
#define WM_CLOSE 0x0010
#define WM_QUIT 0x0012
#define WM_ERASEBKGND 0x0014
#define WM_SHOWWINDOW 0x0018
#define WM_ACTIVATEAPP 0x001C
#define WM_NCCREATE 0x0081
#define WM_NCDESTROY 0x0082
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_SYSKEYUP 0x0105
#define WM_SYSCOMMAND 0x0112
#define WM_MOUSEMOVE 0x0200
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MBUTTONDOWN 0x0207
#define WM_MBUTTONUP 0x0208
#define WM_MOUSEWHEEL 0x020A

/* --- windows and classes ------------------------------------------------------------------------ */
#define MAX_CLASSES 16
#define MAX_WINDOWS 16
#define HWND_BASE 0x00010010u
#define HWND_STRIDE 0x10u

static struct
{
    char name[64];
    uint32_t wndproc;
} g_classes[MAX_CLASSES];

typedef struct Wnd
{
    int used;
    uint32_t hwnd, wndproc, tid, style;
    int x, y, w, h, visible;
    int fullscreen; /* a full-screen D3D device is on it */
    SDL_Window* sdl;
    /* its size on screen, when that is not w x h: the player made it full screen or a window of
     * another size (user32_request_display, resizing). The game keeps drawing at w x h, stretched to
     * this; the mouse is mapped back. 0 when they are the same. */
    int sw, sh;
    uint32_t userdata; /* GWL_USERDATA */
    uint32_t exstyle;  /* GWL_EXSTYLE */
    char title[128];
    uint32_t parent, id; /* a child window's parent and control ID */
    int disabled;
    int paint_pending; /* InvalidateRect posted WM_PAINT; BeginPaint / ValidateRect clear it */
    /* COMCTL32 subclasses (SetWindowSubclass), oldest first: messages go to the newest, and on down
     * through DefSubclassProc, before the window procedure */
    struct
    {
        uint32_t proc, id, ref;
    } sub[8];
    int nsub;
} Wnd;
static Wnd g_wnds[MAX_WINDOWS];
static uint32_t g_focus;
static int g_sdl_up;
static float g_ui_aspect; /* --ui-aspect: width / height of the interface's box, 0 off */

static Wnd* wnd(uint32_t hwnd)
{
    if (hwnd < HWND_BASE || (hwnd - HWND_BASE) % HWND_STRIDE)
        return NULL;
    uint32_t i = (hwnd - HWND_BASE) / HWND_STRIDE;
    return i < MAX_WINDOWS && g_wnds[i].used ? &g_wnds[i] : NULL;
}

/* The fraction of the client's width the interface keeps under --ui-aspect: 1 when it is off or the
 * window is no wider than the aspect. */
/* the window's size as it is shown */
static void shown(const Wnd* w, int* sw, int* sh)
{
    *sw = w->sw > 0 ? w->sw : w->w;
    *sh = w->sh > 0 ? w->sh : w->h;
}

/* a point in the shown window, in the game's w x h */
/* where the last mouse motion over a window of ours put the cursor, in its client coordinates (the
 * game's w x h): what GetCursorPos answers while that window has focus */
static uint32_t g_mouse_wnd;
static int g_mouse_x, g_mouse_y;

/* The presenter: the game's finished frames (user32_present), drawn into its window with an SDL
 * renderer, letterboxed at the frame's shape. A frame that comes faster than the screen can use, or
 * from another thread, waits for the pump. */
static struct
{
    SDL_Window* win; /* the window the renderer belongs to */
    SDL_Renderer* r;
    SDL_Texture* tex;
    int tw, th;      /* the texture's size */
    int ow, oh;      /* the window's pixels it was last drawn into */
    SDL_Texture* scaled; /* the texture whose scale mode was set for them */
    uint32_t* px;    /* the last frame, 0x00RRGGBB */
    int w, h;
    size_t cap;
    int dirty, failed;
    uint64_t last_ns;  /* when a frame was last drawn */
    uint64_t first_ns; /* when the first frame came: scripted input counts from it */
    char wshot[256];   /* scripted input's "wshot": the window's picture, read back at the next draw */
} g_pres;

/* What user32_present gets is a canvas: the game's picture at g_frame in it, with whatever the
 * shell (shell.c) draws around and over it. g_reserved_w: the width the canvas has beyond the
 * game's screen (the side panel's), taken off the screen the game is told of. */
static int g_reserved_w;
/* the columns cut off the game's screen beyond that: the game draws its picture sheared at a width
 * that isn't a multiple of 4 (1366, 1726), so it is told the width cut down to one */
static int g_cut;
static int canvas_extra(void) { return g_reserved_w + g_cut; }
int user32_canvas_extra(void) { return canvas_extra(); }
static struct
{
    int x, y, w, h, set;
} g_frame;
int (*user32_canvas_mouse)(int what, int x, int y, int button);

void user32_reserve_width(int w) { g_reserved_w = w > 0 ? w : 0; }

void user32_set_frame_rect(int x, int y, int w, int h)
{
    g_frame.x = x, g_frame.y = y, g_frame.w = w, g_frame.h = h, g_frame.set = w > 0 && h > 0;
}

/* a point in the shown window (SDL's window coordinates) -> the canvas */
static int to_canvas(const Wnd* w, float x, float y, float* cx, float* cy)
{
    if (g_pres.r && g_pres.win == w->sdl && g_pres.w > 0 && g_pres.h > 0)
        return SDL_RenderCoordinatesFromWindow(g_pres.r, x, y, cx, cy);
    return 0;
}

/* a point in the shown window (SDL's window coordinates) -> the game's client (w x h) */
static void to_game(const Wnd* w, float x, float y, int* gx, int* gy)
{
    float fx = x, fy = y;
    if (to_canvas(w, x, y, &fx, &fy))
    {
        /* the canvas, then the game's picture in it, then the client (the same size, unless the
         * game's window is another size) */
        float px = 0, py = 0, pw = (float)g_pres.w, ph = (float)g_pres.h;
        if (g_frame.set)
            px = (float)g_frame.x, py = (float)g_frame.y, pw = (float)g_frame.w, ph = (float)g_frame.h;
        fx = (fx - px) * (float)w->w / pw;
        fy = (fy - py) * (float)w->h / ph;
    }
    else
    {
        fx = w->sw > 0 ? x * (float)w->w / (float)w->sw : x;
        fy = w->sh > 0 ? y * (float)w->h / (float)w->sh : y;
    }
    /* over the bars around a letterboxed frame: its nearest edge */
    *gx = fx < 0 ? 0 : w->w > 0 && fx >= (float)w->w ? w->w - 1 : (int)fx;
    *gy = fy < 0 ? 0 : w->h > 0 && fy >= (float)w->h ? w->h - 1 : (int)fy;
}

/* the other way: a point in the game's client (or, canvas, in the canvas) -> SDL's window
 * coordinates (scripted input) */
static void from_game(const Wnd* w, int gx, int gy, int canvas, float* x, float* y)
{
    float fx = (float)gx + 0.5f, fy = (float)gy + 0.5f;
    if (g_pres.r && g_pres.win == w->sdl && w->w > 0 && w->h > 0)
    {
        float cx = fx, cy = fy;
        if (!canvas)
        {
            float px = 0, py = 0, pw = (float)g_pres.w, ph = (float)g_pres.h;
            if (g_frame.set)
                px = (float)g_frame.x, py = (float)g_frame.y, pw = (float)g_frame.w, ph = (float)g_frame.h;
            cx = px + fx * pw / (float)w->w, cy = py + fy * ph / (float)w->h;
        }
        if (SDL_RenderCoordinatesToWindow(g_pres.r, cx, cy, x, y))
            return;
    }
    *x = w->sw > 0 && w->w > 0 ? fx * (float)w->sw / (float)w->w : fx;
    *y = w->sh > 0 && w->h > 0 ? fy * (float)w->sh / (float)w->h : fy;
}

static float ui_squeeze(const Wnd* w)
{
    int sw, sh;
    shown(w, &sw, &sh);
    if (!(g_ui_aspect > 0) || sw <= 0 || sh <= 0)
        return 1.0f;
    float s = g_ui_aspect * (float)sh / (float)sw; /* the shape the player sees */
    return s < 1.0f ? s : 1.0f;
}

/* The game takes one mouse position for its interface and its 3D world alike. Over the interface
 * (where d3d8.c drew it last frame: user32_ui_hit) the cursor's client x goes to the game as the x
 * the game drew there before its draws were squeezed toward the middle, so its hit tests line up;
 * over the world it goes as it is, so picking and the target arrow do. A press keeps its mode until
 * the buttons are up (dragging a window out over the world). The game's own cursor is drawn to
 * match (user32_mouse_raw). */
int (*user32_ui_hit)(float fx, float fy);
static int g_mouse_raw = 1, g_mouse_held;

static float g_mouse_fx, g_mouse_fy; /* where the game was last told the cursor is: 0..1 of the client */

int user32_mouse_raw(void) { return g_mouse_raw; }

void user32_mouse_given(float* fx, float* fy) { *fx = g_mouse_fx, *fy = g_mouse_fy; }

static int ui_unsqueeze_x(const Wnd* w, int x, int y)
{
    float s = ui_squeeze(w);
    if (s >= 1.0f)
        return g_mouse_raw = 1, x;
    if (!g_mouse_held)
        g_mouse_raw = !(user32_ui_hit && user32_ui_hit(((float)x + 0.5f) / (float)w->w, ((float)y + 0.5f) / (float)w->h));
    g_mouse_fy = ((float)y + 0.5f) / (float)w->h;
    if (g_mouse_raw)
        return g_mouse_fx = ((float)x + 0.5f) / (float)w->w, x;
    float c = (float)w->w * 0.5f, gx = c + ((float)x - c) / s;
    int r = gx < 0 ? 0 : gx > (float)(w->w - 1) ? w->w - 1 : (int)(gx + 0.5f);
    g_mouse_fx = ((float)r + 0.5f) / (float)w->w;
    return r;
}

static Wnd* wnd_of_sdl(SDL_WindowID id)
{
    for (int i = 0; i < MAX_WINDOWS; ++i)
        if (g_wnds[i].used && g_wnds[i].sdl && SDL_GetWindowID(g_wnds[i].sdl) == id)
            return &g_wnds[i];
    return NULL;
}

static SDL_Window* g_adopt;

void user32_adopt_window(void* sdl_window)
{
    g_adopt = sdl_window;
}

static void sdl_up(void)
{
    if (g_sdl_up)
        return;
    /* full screen in place, as on Windows, unless the sign-in screen chose a macOS Space already
     * (it starts SDL first, with the player's choice) */
    if (!SDL_GetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES))
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
    if (getenv("EVN_INPUT") && *getenv("EVN_INPUT")) /* scripted: shown, but not given the focus */
    {
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, "0");
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD))
        rt_log("[recomp] SDL_Init: %s\n", SDL_GetError());
    g_sdl_up = 1;
}

static int show_window(Wnd* w, int show);

/* the subclass a DefSubclassProc on this thread passes on from (the one running), per window */
static RT_TLS struct Wnd* t_sub_wnd;
static RT_TLS int t_sub_level;

/* the message at subclass `level` of w's chain (-1: the window procedure itself) */
static uint32_t call_chain(Wnd* w, int level, uint32_t msg, uint32_t wp, uint32_t lp)
{
    if (level < 0 || level >= w->nsub)
    {
        uint32_t a[4] = { w->hwnd, msg, wp, lp };
        return guest_call(w->wndproc, 4, a);
    }
    struct Wnd* pw = t_sub_wnd;
    int pl = t_sub_level;
    t_sub_wnd = w, t_sub_level = level;
    /* SUBCLASSPROC: stdcall (hwnd, msg, wParam, lParam, uIdSubclass, dwRefData) */
    uint32_t a[6] = { w->hwnd, msg, wp, lp, w->sub[level].id, w->sub[level].ref };
    uint32_t r = guest_call(w->sub[level].proc, 6, a);
    t_sub_wnd = pw, t_sub_level = pl;
    return r;
}

/* the window procedure, called as the guest would: stdcall (hwnd, msg, wParam, lParam), through
 * any subclasses */
static uint32_t call_wndproc(Wnd* w, uint32_t msg, uint32_t wp, uint32_t lp)
{
    uint32_t r = call_chain(w, w->nsub - 1, msg, wp, lp);
    /* EVN_MSGLOG: input and activation messages as the window got them */
    static int log = -1;
    if (log < 0)
        log = getenv("EVN_MSGLOG") != NULL;
    if (log && ((msg >= 0x100 && msg <= 0x109) || (msg >= 0x200 && msg <= 0x20A) || msg == 0x06 || msg == 0x1C || msg == 0x07 ||
                msg == 0x08))
        rt_log("[user32] message %04x (%08x, %08x) to %08x through %d subclasses = %08x\n", msg, wp, lp, w->hwnd, w->nsub, r);
    return r;
}

/* --- message queues -------------------------------------------------------------------------------- */
typedef struct Msg
{
    uint32_t hwnd, message, wparam, lparam, time;
    int32_t x, y;
} Msg;

#define QUEUE_LEN 1024
typedef struct Queue
{
    uint32_t tid;
    Msg m[QUEUE_LEN];
    unsigned head, count;
} Queue;
static Queue g_queues[16];
static volatile uint32_t g_qlock;

static void qlock(void) { while (plat_atomic_cas32(&g_qlock, 0, 1) != 0) plat_yield(); }
static void qunlock(void) { plat_atomic_cas32(&g_qlock, 1, 0); }

static Queue* queue_of(uint32_t tid)
{
    for (int i = 0; i < 16; ++i)
        if (g_queues[i].tid == tid)
            return &g_queues[i];
    for (int i = 0; i < 16; ++i)
        if (!g_queues[i].tid)
        {
            g_queues[i].tid = tid;
            return &g_queues[i];
        }
    return NULL;
}

static int post(uint32_t tid, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp)
{
    qlock();
    Queue* q = queue_of(tid);
    if (!q || q->count == QUEUE_LEN)
    {
        qunlock();
        return 0;
    }
    Msg* m = &q->m[(q->head + q->count++) % QUEUE_LEN];
    m->hwnd = hwnd;
    m->message = msg;
    m->wparam = wp;
    m->lparam = lp;
    m->time = (uint32_t)(rt_monotonic_ns() / 1000000u);
    m->x = m->y = 0;
    qunlock();
    k_poke(); /* wakes MsgWaitForMultipleObjects */
    return 1;
}

/* takes the first message for hwnd (0 = any) in [lo, hi] (0,0 = any) */
static int take(uint32_t tid, uint32_t hwnd, uint32_t lo, uint32_t hi, int remove, Msg* out)
{
    qlock();
    Queue* q = queue_of(tid);
    for (unsigned k = 0; q && k < q->count; ++k)
    {
        Msg* m = &q->m[(q->head + k) % QUEUE_LEN];
        if ((hwnd && m->hwnd != hwnd) || ((lo || hi) && (m->message < lo || m->message > hi)))
            continue;
        *out = *m;
        if (remove)
        {
            for (unsigned j = k; j + 1 < q->count; ++j)
                q->m[(q->head + j) % QUEUE_LEN] = q->m[(q->head + j + 1) % QUEUE_LEN];
            q->count--;
        }
        qunlock();
        return 1;
    }
    qunlock();
    return 0;
}

static unsigned queued(uint32_t tid)
{
    qlock();
    Queue* q = queue_of(tid);
    unsigned n = q ? q->count : 0;
    qunlock();
    return n;
}

/* --- SDL events -> Win32 messages ------------------------------------------------------------------- */
static uint8_t g_keys[256]; /* VK -> 0x80 pressed */
/* The host's steering (shell.c): VK_LEFT / VK_RIGHT held while the cursor rests in the canvas'
 * edge bands during flight, overlaid over g_keys when the game polls key state (user32_steer) */
static int g_steer_l, g_steer_r;

void user32_steer(int left, int right)
{
    g_steer_l = left, g_steer_r = right;
}

/* a VK code held, by a real key or by the host's steering */
static int vk_down(int vk)
{
    return g_keys[vk] || (vk == 0x25 && g_steer_l) || (vk == 0x27 && g_steer_r);
}

static uint32_t vk_of(SDL_Scancode sc)
{
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
        return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
        return '1' + (sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0)
        return '0';
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)
        return 0x70 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9)
        return 0x61 + (sc - SDL_SCANCODE_KP_1);
    switch (sc)
    {
    case SDL_SCANCODE_KP_0: return 0x60;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: return 0x0D;
    case SDL_SCANCODE_ESCAPE: return 0x1B;
    case SDL_SCANCODE_BACKSPACE: return 0x08;
    case SDL_SCANCODE_TAB: return 0x09;
    case SDL_SCANCODE_SPACE: return 0x20;
    case SDL_SCANCODE_LEFT: return 0x25;
    case SDL_SCANCODE_UP: return 0x26;
    case SDL_SCANCODE_RIGHT: return 0x27;
    case SDL_SCANCODE_DOWN: return 0x28;
    case SDL_SCANCODE_INSERT: return 0x2D;
    case SDL_SCANCODE_DELETE: return 0x2E;
    case SDL_SCANCODE_HOME: return 0x24;
    case SDL_SCANCODE_END: return 0x23;
    case SDL_SCANCODE_PAGEUP: return 0x21;
    case SDL_SCANCODE_PAGEDOWN: return 0x22;
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT: return 0x10;
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL: return 0x11;
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT: return 0x12;
    case SDL_SCANCODE_CAPSLOCK: return 0x14;
    case SDL_SCANCODE_NUMLOCKCLEAR: return 0x90;
    case SDL_SCANCODE_SCROLLLOCK: return 0x91;
    case SDL_SCANCODE_PRINTSCREEN: return 0x2C;
    case SDL_SCANCODE_PAUSE: return 0x13;
    case SDL_SCANCODE_KP_MULTIPLY: return 0x6A;
    case SDL_SCANCODE_KP_PLUS: return 0x6B;
    case SDL_SCANCODE_KP_MINUS: return 0x6D;
    case SDL_SCANCODE_KP_PERIOD: return 0x6E;
    case SDL_SCANCODE_KP_DIVIDE: return 0x6F;
    case SDL_SCANCODE_MINUS: return 0xBD;
    case SDL_SCANCODE_EQUALS: return 0xBB;
    case SDL_SCANCODE_LEFTBRACKET: return 0xDB;
    case SDL_SCANCODE_RIGHTBRACKET: return 0xDD;
    case SDL_SCANCODE_BACKSLASH: return 0xDC;
    case SDL_SCANCODE_SEMICOLON: return 0xBA;
    case SDL_SCANCODE_APOSTROPHE: return 0xDE;
    case SDL_SCANCODE_GRAVE: return 0xC0;
    case SDL_SCANCODE_COMMA: return 0xBC;
    case SDL_SCANCODE_PERIOD: return 0xBE;
    case SDL_SCANCODE_SLASH: return 0xBF;
    default: return 0;
    }
}

/* PC set-1 scan codes by virtual key (the keyboard Windows reports in lParam and MapVirtualKey);
 * 0x100 marks the extended keys (E0 prefix). */
static uint16_t scan_of_vk(uint32_t vk)
{
    static const char row1[] = "QWERTYUIOP", row2[] = "ASDFGHJKL", row3[] = "ZXCVBNM";
    for (int i = 0; row1[i]; ++i)
        if (vk == (uint32_t)row1[i])
            return (uint16_t)(0x10 + i);
    for (int i = 0; row2[i]; ++i)
        if (vk == (uint32_t)row2[i])
            return (uint16_t)(0x1E + i);
    for (int i = 0; row3[i]; ++i)
        if (vk == (uint32_t)row3[i])
            return (uint16_t)(0x2C + i);
    if (vk >= '1' && vk <= '9')
        return (uint16_t)(0x02 + vk - '1');
    if (vk >= 0x70 && vk <= 0x79) /* F1-F10 */
        return (uint16_t)(0x3B + vk - 0x70);
    switch (vk)
    {
    case '0': return 0x0B;
    case 0x1B: return 0x01;
    case 0xBD: return 0x0C;
    case 0xBB: return 0x0D;
    case 0x08: return 0x0E;
    case 0x09: return 0x0F;
    case 0xDB: return 0x1A;
    case 0xDD: return 0x1B;
    case 0x0D: return 0x1C;
    case 0x11: return 0x1D;
    case 0xBA: return 0x27;
    case 0xDE: return 0x28;
    case 0xC0: return 0x29;
    case 0x10: return 0x2A;
    case 0xDC: return 0x2B;
    case 0xBC: return 0x33;
    case 0xBE: return 0x34;
    case 0xBF: return 0x35;
    case 0x6A: return 0x37;
    case 0x12: return 0x38;
    case 0x20: return 0x39;
    case 0x14: return 0x3A;
    case 0x90: return 0x45;
    case 0x91: return 0x46;
    case 0x67: return 0x47;
    case 0x68: return 0x48;
    case 0x69: return 0x49;
    case 0x6D: return 0x4A;
    case 0x64: return 0x4B;
    case 0x65: return 0x4C;
    case 0x66: return 0x4D;
    case 0x6B: return 0x4E;
    case 0x61: return 0x4F;
    case 0x62: return 0x50;
    case 0x63: return 0x51;
    case 0x60: return 0x52;
    case 0x6E: return 0x53;
    case 0x7A: return 0x57; /* F11 */
    case 0x7B: return 0x58; /* F12 */
    case 0x24: return 0x147; /* Home */
    case 0x26: return 0x148; /* Up */
    case 0x21: return 0x149; /* Page Up */
    case 0x25: return 0x14B; /* Left */
    case 0x27: return 0x14D; /* Right */
    case 0x23: return 0x14F; /* End */
    case 0x28: return 0x150; /* Down */
    case 0x22: return 0x151; /* Page Down */
    case 0x2D: return 0x152; /* Insert */
    case 0x2E: return 0x153; /* Delete */
    case 0x6F: return 0x135; /* keypad / */
    default: return 0;
    }
}

/* MK_ flags: the buttons as the game was last told them (scripted input included), Shift, Ctrl */
static uint32_t mouse_keys(void)
{
    return (g_keys[1] ? 1u : 0) | (g_keys[2] ? 2u : 0) | (g_keys[4] ? 0x10u : 0) | (g_keys[0x10] ? 4u : 0) | (g_keys[0x11] ? 8u : 0);
}

/* A window (the player's choice, in the launcher: user32_set_windowed; EVN_WINDOWED=0 or 1 over it):
 * a full-screen game is shown in a window instead (within 90% of the desktop, at the game's shape,
 * resizable), and the game is not told: it keeps its mode and its window at 0,0. Cmd+F or Alt+Enter
 * still puts it full screen. */
static int g_windowed = -1;

void user32_set_windowed(int on)
{
    const char* s = getenv("EVN_WINDOWED");
    g_windowed = s && *s ? *s != '0' : on != 0;
}

static int windowed(void)
{
    if (g_windowed < 0)
        user32_set_windowed(0);
    return g_windowed;
}

int user32_is_windowed(void) { return windowed(); }

/* EVN_INPUT=<file>: scripted input (below). Such a run leaves the player's screen alone: its window
 * does not take the focus, the game is kept active without it, and the real mouse and keyboard are
 * ignored. */
/* EVN_INPUT, copied: getenv's pointer is into the environment, which moves when anything in the
 * process sets a variable (under Wine the script vanished a second in, once Media Foundation's
 * music came in). The first caller copies it; another thread meanwhile sees no script, for that
 * call only. */
static const char* script_path(void)
{
    static char p[1024];
    static volatile uint32_t state; /* 0 not read, 1 reading, 2 read */
    if (plat_atomic_add32(&state, 0) != 2)
    {
        if (plat_atomic_cas32(&state, 0, 1) != 0)
            return NULL;
        const char* e = getenv("EVN_INPUT");
        snprintf(p, sizeof p, "%s", e ? e : "");
        plat_atomic_cas32(&state, 1, 2);
    }
    return p[0] ? p : NULL;
}
#define SCRIPT_ID 0x5C1u /* the `which` of scripted mouse and keyboard events */

/* Pumps SDL on the window's thread and turns its events into queued messages. */
/* --- the player's window or full screen ------------------------------------------------------------
 * host64's hotkeys and the launcher's live window mode ask for it (from any thread); the pump does
 * it, on the thread SDL's windows belong to. The game is not told: it keeps its resolution and its
 * device, and what it draws is stretched to the window (the mouse mapped back, the scene's and the
 * interface's shape following the window's). */
static volatile int g_display_request = -1; /* 0 a window, 1 full screen, 2 the other one */
void (*user32_on_display)(int full);

void user32_request_display(int mode) { g_display_request = mode; }

static Wnd* main_wnd(void)
{
    Wnd* w = wnd(g_focus);
    if (w && w->sdl)
        return w;
    for (int i = 0; i < MAX_WINDOWS; ++i)
        if (g_wnds[i].used && g_wnds[i].sdl)
            return &g_wnds[i];
    return NULL;
}

static void note_shown(Wnd* w)
{
    int sw = 0, sh = 0;
    SDL_GetWindowSize(w->sdl, &sw, &sh);
    w->sw = sw != w->w || sh != w->h ? sw : 0;
    w->sh = sw != w->w || sh != w->h ? sh : 0;
}

static void make_resizable(Wnd* w, int on);
static void host_desktop(uint32_t* w, uint32_t* h, uint32_t* hz);
/* The zoom (user32_set_zoom): the screen's pixels to one of the game's. 0, the default, is the
 * screen's own density: the game is given the screen's points (1920 x 1080 on a 4K screen that looks
 * like 1920 x 1080), drawn enlarged, the size everything else on the screen is; 1 gives the game
 * every pixel (3840 x 2160 there), everything at half the size. */
static float g_zoom;

static float zoom(void) { return g_zoom > 0.0f ? g_zoom : user32_display_density(); }

/* the game's pixels as SDL's window units (points): the same at the screen's own density; at a zoom
 * of 1 on a Retina screen, a window the game makes 3644 wide is 1822 points (else the window is
 * twice the screen, and drawn at twice the scale) */
static float points_per_px(void) { return zoom() / user32_display_density(); }

static int to_points(int px)
{
    float k = points_per_px();
    return k == 1.0f ? px : (int)lroundf((float)px * k);
}

/* a window with a frame, at the game's shape: the game's size, within 90% of the desktop (a window
 * the size of the desktop is no window), resizable, centered */
static void fit_window(Wnd* w)
{
    SDL_SetWindowFullscreen(w->sdl, false);
    SDL_SetWindowBordered(w->sdl, true);
    make_resizable(w, 1);
    uint32_t dw, dh, hz;
    host_desktop(&dw, &dh, &hz);
    int cw = w->w + (w == main_wnd() ? canvas_extra() : 0), ch = w->h; /* the canvas */
    float k = points_per_px();
    cw = (int)((float)cw * k), ch = (int)((float)ch * k), k = 1.0f;
    if (cw > (int)(dw * 0.9f))
        k = (float)dw * 0.9f / (float)cw;
    if (ch * k > dh * 0.9f)
        k = (float)dh * 0.9f / (float)ch;
    SDL_SetWindowSize(w->sdl, (int)(cw * k), (int)(ch * k));
    SDL_SetWindowPosition(w->sdl, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

static void apply_display_request(void)
{
    int r = g_display_request;
    if (r < 0)
        return;
    g_display_request = -1;
    Wnd* w = main_wnd();
    if (!w)
        return;
    int full = r == 2 ? !(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN) : r;
    if (full)
    {
        make_resizable(w, 0);
        SDL_SetWindowFullscreenMode(w->sdl, NULL); /* the desktop's own mode: no mode change */
        SDL_SetWindowFullscreen(w->sdl, true);
    }
    else
        fit_window(w);
    SDL_SyncWindow(w->sdl);
    note_shown(w);
    g_pres.dirty = g_pres.px != NULL; /* drawn again at the new size */
    rt_log("[recomp] display: %s\n", full ? "full screen" : "a window");
    g_windowed = !full; /* the game's size changing again keeps to it */
    if (user32_on_display)
        user32_on_display(full);
}

/* --- the presenter -------------------------------------------------------------------------------- */
int (*user32_save_png)(const char* path, const uint32_t* px, int w, int h);
static void pres_drop(void)
{
    if (g_pres.tex)
        SDL_DestroyTexture(g_pres.tex);
    if (g_pres.r)
        SDL_DestroyRenderer(g_pres.r);
    g_pres.tex = NULL, g_pres.r = NULL, g_pres.win = NULL, g_pres.tw = g_pres.th = 0;
}

/* draws the last frame into the main window: on the thread its window belongs to */
static void pres_draw(void)
{
    Wnd* w = main_wnd();
    if (!w || !w->sdl || !g_pres.px || g_pres.failed)
        return;
    if (g_pres.win != w->sdl)
        pres_drop();
    if (!g_pres.r)
    {
        g_pres.r = SDL_CreateRenderer(w->sdl, NULL);
        if (!g_pres.r)
        {
            rt_log("[recomp] SDL_CreateRenderer: %s (no picture)\n", SDL_GetError());
            g_pres.failed = 1;
            return;
        }
        g_pres.win = w->sdl;
        SDL_SetRenderVSync(g_pres.r, 0); /* the game paces itself */
        rt_log("[recomp] drawing frames with SDL's %s renderer\n", SDL_GetRendererName(g_pres.r));
    }
    if (!g_pres.tex || g_pres.tw != g_pres.w || g_pres.th != g_pres.h)
    {
        if (g_pres.tex)
            SDL_DestroyTexture(g_pres.tex);
        g_pres.tex = SDL_CreateTexture(g_pres.r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, g_pres.w, g_pres.h);
        if (!g_pres.tex)
        {
            rt_log("[recomp] SDL_CreateTexture %d x %d: %s\n", g_pres.w, g_pres.h, SDL_GetError());
            g_pres.failed = 1;
            return;
        }
        g_pres.tw = g_pres.w, g_pres.th = g_pres.h;
        SDL_SetRenderLogicalPresentation(g_pres.r, g_pres.w, g_pres.h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    }
    /* enlarged (the game's 1920 on a Retina screen's 3840, say): sharp pixels, as on the game's own
     * screen, not smoothed; shrunk (a small window): smoothed */
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(g_pres.r, &ow, &oh);
    if (ow != g_pres.ow || oh != g_pres.oh || g_pres.tex != g_pres.scaled)
    {
        int up = ow >= g_pres.w && oh >= g_pres.h;
        SDL_SetTextureScaleMode(g_pres.tex, up ? SDL_SCALEMODE_PIXELART : SDL_SCALEMODE_LINEAR);
        g_pres.ow = ow, g_pres.oh = oh, g_pres.scaled = g_pres.tex;
        rt_log("[present] %d x %d drawn into %d x %d pixels (%s)\n", g_pres.w, g_pres.h, ow, oh,
               ow == g_pres.w && oh == g_pres.h ? "one to one" : up ? "enlarged, sharp" : "shrunk, smoothed");
    }
    SDL_UpdateTexture(g_pres.tex, NULL, g_pres.px, g_pres.w * 4);
    SDL_SetRenderDrawColor(g_pres.r, 0, 0, 0, 255);
    SDL_RenderClear(g_pres.r);
    SDL_RenderTexture(g_pres.r, g_pres.tex, NULL, NULL);
    if (g_pres.wshot[0])
    {
        SDL_Surface* got = SDL_RenderReadPixels(g_pres.r, NULL);
        SDL_Surface* rgb = got ? SDL_ConvertSurface(got, SDL_PIXELFORMAT_XRGB8888) : NULL;
        int ok = 0;
        if (rgb && user32_save_png)
        {
            uint32_t* tight = (uint32_t*)malloc((size_t)rgb->w * (size_t)rgb->h * 4);
            if (tight)
            {
                for (int y = 0; y < rgb->h; ++y)
                    memcpy(tight + (size_t)y * (size_t)rgb->w, (const char*)rgb->pixels + (size_t)y * (size_t)rgb->pitch, (size_t)rgb->w * 4);
                ok = user32_save_png(g_pres.wshot, tight, rgb->w, rgb->h);
                free(tight);
            }
        }
        rt_log("[input] window %d x %d -> %s%s\n", rgb ? rgb->w : 0, rgb ? rgb->h : 0, g_pres.wshot, ok ? "" : " (failed)");
        SDL_DestroySurface(rgb);
        SDL_DestroySurface(got);
        g_pres.wshot[0] = 0;
    }
    SDL_RenderPresent(g_pres.r);
    g_pres.dirty = 0;
    g_pres.last_ns = rt_monotonic_ns();
}

static int on_window_thread(void)
{
    Wnd* w = main_wnd();
    return w && w->tid == gt_self()->tid;
}

/* Takes the frame: the pixel buffer (the "shot" action writes from it) and the frame clock
 * (first_ns, which scripted input times its actions from). */
static void frame_note(const uint32_t* px, int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    size_t n = (size_t)w * (size_t)h;
    if (n > g_pres.cap)
    {
        uint32_t* p = (uint32_t*)realloc(g_pres.px, n * 4);
        if (!p)
            return;
        g_pres.px = p, g_pres.cap = n;
    }
    memcpy(g_pres.px, px, n * 4);
    g_pres.w = w, g_pres.h = h, g_pres.dirty = 1;
    if (!g_pres.first_ns)
        g_pres.first_ns = rt_monotonic_ns();
}

void user32_present(const uint32_t* px, int w, int h)
{
    frame_note(px, w, h);
    /* at most one draw in 8 ms: the game's screen can change several times a frame */
    uint64_t now = rt_monotonic_ns();
    if (on_window_thread() && now - g_pres.last_ns >= 8000000u)
        pres_draw();
}

/* present.c's headless path: the frame clock and the "shot" pixel buffer, without drawing to
 * the window. Scripted input (EVN_INPUT) times itself from first_ns, so headless runs need it. */
void user32_frame_headless(const uint32_t* px, int w, int h)
{
    frame_note(px, w, h);
}

/* --- scripted input (EVN_INPUT=<file>) --------------------------------------------------------------
 * For repeatable runs: one action a line, at a time in milliseconds from the first frame ("+ms": after
 * the line before), at a point in the game's client (its screen):
 *   2000 click 512 300          (+ "right" for the right button; held 100 ms)
 *   +500 move 100 100
 *   +500 down 10 10 / up 20 20  (a drag)
 *   +500 cclick 40 300          (cclick, cmove, cdown, cup: at a point in the canvas, the whole
 *                                picture with the shell's additions, not the game's screen)
 *   +500 key Return             (an SDL key name: Escape, Space, Left, A, F1 ...; held 100 ms)
 *   +500 key Up 1500            (held 1500 ms)
 *   +500 type Kestrel
 *   +500 shot out/menu.png      (the last frame, as a PNG)
 *   +500 wshot out/win.png      (what the window shows: the frame as drawn there, bars and all)
 *   +500 log reached the menu
 *   +500 quit
 * '#' starts a comment. The run's log marks each action with "[input]". */
typedef struct Act
{
    uint64_t ms;
    int line;
    char op[8];
    char arg[240];
} Act;
static Act* g_acts;
static int g_nacts, g_next_act;
/* pump() runs on more than one thread (the game's loop, and the shell's waits): the script is
 * loaded once and its actions taken by one thread at a time */
static volatile uint32_t g_acts_state; /* 0 not loaded, 1 loading, 2 loaded */
static volatile uint32_t g_acts_busy;

static int act_cmp(const void* a, const void* b)
{
    const Act *x = (const Act*)a, *y = (const Act*)b;
    return x->ms < y->ms ? -1 : x->ms > y->ms ? 1 : x->line - y->line; /* stable */
}

static void script_add(uint64_t ms, int line, const char* op, const char* arg)
{
    Act* a = (Act*)realloc(g_acts, sizeof(Act) * (size_t)(g_nacts + 1));
    if (!a)
        return;
    g_acts = a;
    a = &g_acts[g_nacts++];
    a->ms = ms, a->line = line;
    snprintf(a->op, sizeof a->op, "%s", op);
    snprintf(a->arg, sizeof a->arg, "%s", arg);
}

static void script_load(const char* path)
{
    FILE* f = fopen(path, "r");
    if (!f)
    {
        rt_log("[input] cannot read %s\n", path);
        return;
    }
    char buf[512];
    uint64_t t = 0;
    int line = 0;
    while (fgets(buf, sizeof buf, f))
    {
        ++line;
        char* p = buf;
        char* hash = strchr(p, '#');
        if (hash)
            *hash = 0;
        size_t n = strlen(p);
        while (n && (p[n - 1] == '\n' || p[n - 1] == '\r' || p[n - 1] == ' ' || p[n - 1] == '\t'))
            p[--n] = 0;
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!*p)
            continue;
        int rel = *p == '+';
        char* end;
        uint64_t ms = strtoull(p + rel, &end, 10);
        if (end == p + rel)
        {
            rt_log("[input] %s:%d: no time\n", path, line);
            continue;
        }
        t = rel ? t + ms : ms;
        p = end;
        while (*p == ' ' || *p == '\t')
            ++p;
        char op[16] = { 0 };
        int k = 0;
        while (*p && *p != ' ' && *p != '\t' && k < 15)
            op[k++] = *p++;
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!strcmp(op, "click") || !strcmp(op, "cclick")) /* a press and, 100 ms on, its release */
        {
            script_add(t, line, op[0] == 'c' && op[1] == 'c' ? "cdown" : "down", p);
            script_add(t + 100, line, op[0] == 'c' && op[1] == 'c' ? "cup" : "up", p);
        }
        else if (!strcmp(op, "key")) /* a key held, 100 ms or as long as given */
        {
            char name[64] = { 0 };
            unsigned hold = 100;
            if (sscanf(p, "%63s %u", name, &hold) < 1)
                continue;
            script_add(t, line, "kdown", name);
            script_add(t + hold, line, "kup", name);
        }
        else
            script_add(t, line, op, p);
    }
    fclose(f);
    qsort(g_acts, (size_t)g_nacts, sizeof(Act), act_cmp);
    rt_log("[input] %s: %d actions\n", path, g_nacts);
}

static void script_mouse(Wnd* w, const char* op, const char* arg)
{
    int canvas = op[0] == 'c'; /* cmove, cdown, cup: at a point in the canvas, not the game's screen */
    if (canvas)
        ++op;
    int gx = 0, gy = 0;
    char which[16] = { 0 };
    if (sscanf(arg, "%d %d %15s", &gx, &gy, which) < 2)
    {
        rt_log("[input] %s: needs x y\n", op);
        return;
    }
    float x, y;
    from_game(w, gx, gy, canvas, &x, &y);
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = SDL_GetWindowID(w->sdl);
    e.motion.which = SCRIPT_ID;
    e.motion.x = x, e.motion.y = y;
    SDL_PushEvent(&e);
    if (!strcmp(op, "move"))
        return;
    memset(&e, 0, sizeof e);
    int down = !strcmp(op, "down");
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(w->sdl);
    e.button.which = SCRIPT_ID;
    e.button.button = !strcmp(which, "right") ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = x, e.button.y = y;
    SDL_PushEvent(&e);
}

static void script_key(Wnd* w, const char* name, int down)
{
    /* SDL names a punctuation key by its own character; a script may spell it out ("Backslash") */
    static const char* const ALIAS[][2] = { { "Backslash", "\\" }, { "Slash", "/" }, { "Comma", "," }, { "Period", "." },
        { "Semicolon", ";" }, { "Apostrophe", "'" }, { "Quote", "'" }, { "Grave", "`" }, { "Backquote", "`" },
        { "Minus", "-" }, { "Equals", "=" }, { "LeftBracket", "[" }, { "RightBracket", "]" } };
    for (unsigned i = 0; i < sizeof ALIAS / sizeof ALIAS[0]; ++i)
        if (!SDL_strcasecmp(name, ALIAS[i][0]))
            name = ALIAS[i][1];
    SDL_Scancode sc = SDL_GetScancodeFromName(name);
    if (sc == SDL_SCANCODE_UNKNOWN)
    {
        rt_log("[input] no key named \"%s\"\n", name);
        return;
    }
    {
        SDL_Event e;
        memset(&e, 0, sizeof e);
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.windowID = SDL_GetWindowID(w->sdl);
        e.key.which = SCRIPT_ID;
        e.key.scancode = sc;
        e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
        e.key.down = down;
        SDL_PushEvent(&e);
    }
}

static int g_tap_sc = -1;
static uint64_t g_tap_up_ns;

static void push_key(SDL_Scancode sc, int down)
{
    Wnd* w = main_wnd();
    if (!w || !w->sdl)
        return;
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.windowID = SDL_GetWindowID(w->sdl);
    e.key.which = SCRIPT_ID;
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    e.key.down = down;
    SDL_PushEvent(&e);
}

void user32_tap_key(int scancode)
{
    if (g_tap_sc >= 0)
        push_key((SDL_Scancode)g_tap_sc, 0);
    push_key((SDL_Scancode)scancode, 1);
    g_tap_sc = scancode;
    g_tap_up_ns = rt_monotonic_ns() + 100000000u;
}

/* the actions that are due, as SDL events the pump then takes like any other */
static void script_run(void)
{
    if (g_tap_sc >= 0 && rt_monotonic_ns() >= g_tap_up_ns)
    {
        push_key((SDL_Scancode)g_tap_sc, 0);
        g_tap_sc = -1;
    }
    const char* path = script_path();
    if (!path)
        return;
    if (plat_atomic_add32(&g_acts_state, 0) != 2)
    {
        if (plat_atomic_cas32(&g_acts_state, 0, 1) != 0)
            return; /* another thread is loading it */
        script_load(path);
        plat_atomic_cas32(&g_acts_state, 1, 2);
    }
    Wnd* w = main_wnd();
    if (!g_pres.first_ns || !w)
        return;
    if (plat_atomic_cas32(&g_acts_busy, 0, 1) != 0)
        return; /* another thread is taking them */
    uint64_t now = (rt_monotonic_ns() - g_pres.first_ns) / 1000000u;
    while (g_next_act < g_nacts && g_acts[g_next_act].ms <= now)
    {
        Act* a = &g_acts[g_next_act++];
        rt_log("[input] %llu ms: %s %s\n", (unsigned long long)now, a->op, a->arg);
        if (!strcmp(a->op, "move") || !strcmp(a->op, "down") || !strcmp(a->op, "up") || !strcmp(a->op, "cmove") ||
            !strcmp(a->op, "cdown") || !strcmp(a->op, "cup"))
            script_mouse(w, a->op, a->arg);
        else if (!strcmp(a->op, "kdown") || !strcmp(a->op, "kup"))
            script_key(w, a->arg, a->op[1] == 'd');
        else if (!strcmp(a->op, "type"))
        {
            SDL_Event e;
            memset(&e, 0, sizeof e);
            e.type = SDL_EVENT_TEXT_INPUT;
            e.text.windowID = SDL_GetWindowID(w->sdl);
            e.text.text = SDL_strdup(a->arg); /* the event keeps a pointer: kept for the run */
            SDL_PushEvent(&e);
        }
        else if (!strcmp(a->op, "shot"))
        {
            if (!g_pres.px || !user32_save_png || !user32_save_png(a->arg, g_pres.px, g_pres.w, g_pres.h))
                rt_log("[input] cannot write %s\n", a->arg);
        }
        else if (!strcmp(a->op, "wshot")) /* what the window shows, bars and all */
        {
            snprintf(g_pres.wshot, sizeof g_pres.wshot, "%s", a->arg);
            g_pres.dirty = g_pres.px != NULL;
        }
        else if (!strcmp(a->op, "log"))
            ;
        else if (!strcmp(a->op, "quit"))
        {
            rt_log("[input] quit\n");
            fflush(NULL);
            _Exit(0);
        }
        else
            rt_log("[input] line %d: no action \"%s\"\n", a->line, a->op);
    }
    plat_atomic_cas32(&g_acts_busy, 1, 0);
}

static int (*g_close_handler)(void); /* host64: a logout before the run ends */
int (*user32_input_held)(void);
void (*user32_pump_hook)(void);

/* The host's and the shell's turn, before the game's: what they take, the game never sees, its
 * DirectInput view included. */
static int hooked(const SDL_Event* e)
{
    float cx, cy;
    Wnd* w;
    switch (e->type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        return user32_key_hook && user32_key_hook((int)e->key.scancode, (int)e->key.mod, e->type == SDL_EVENT_KEY_DOWN);
    case SDL_EVENT_MOUSE_MOTION:
        w = wnd_of_sdl(e->motion.windowID);
        return w && user32_canvas_mouse && to_canvas(w, e->motion.x, e->motion.y, &cx, &cy) &&
            user32_canvas_mouse(0, (int)cx, (int)cy, 0);
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        w = wnd_of_sdl(e->button.windowID);
        return w && user32_canvas_mouse && to_canvas(w, e->button.x, e->button.y, &cx, &cy) &&
            user32_canvas_mouse(e->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? 1 : 2, (int)cx, (int)cy, e->button.button);
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_WHEEL:
        return user32_input_held && user32_input_held();
    default:
        return 0;
    }
}

static void pump(void)
{
    if (user32_pump_hook)
        user32_pump_hook();
    apply_display_request();
    if (!g_sdl_up)
        return;
    script_run();
    int scripted = script_path() != NULL;
    SDL_Event e;
    while (SDL_PollEvent(&e))
    {
        if (scripted && /* the real mouse and keyboard, in a scripted run: not the game's */
            (((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) && e.key.which != SCRIPT_ID) ||
             (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which != SCRIPT_ID) ||
             ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.button.which != SCRIPT_ID) ||
             e.type == SDL_EVENT_MOUSE_WHEEL))
            continue;
        if (hooked(&e))
            continue;
        if (overlay_event(&e)) /* the overlay's first (a click on its windows, its key): not the game's */
            continue;
        input_sdl_event(&e); /* DirectInput's view of the same events */
        Wnd* w = NULL;
        switch (e.type)
        {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
        {
            w = wnd_of_sdl(e.key.windowID);
            /* Alt+Enter, or Cmd+F on a Mac: a window or full screen, the player's; the game is not told */
            if ((e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)) ||
                (e.key.scancode == SDL_SCANCODE_F && (e.key.mod & SDL_KMOD_GUI)))
            {
                if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat)
                    user32_request_display(2);
                break;
            }
            uint32_t vk = vk_of(e.key.scancode);
            if (!w || !vk)
                break;
            int down = e.type == SDL_EVENT_KEY_DOWN;
            uint32_t scan = scan_of_vk(vk);
            if (e.key.scancode == SDL_SCANCODE_RCTRL || e.key.scancode == SDL_SCANCODE_RALT || e.key.scancode == SDL_SCANCODE_KP_ENTER)
                scan |= 0x100;
            if (e.key.scancode == SDL_SCANCODE_RSHIFT)
                scan = 0x36;
            /* lParam: repeat 1, scan code, extended bit 24, previous state 30, transition 31 */
            uint32_t lp = 1u | ((scan & 0xFFu) << 16) | ((scan & 0x100u) << 16) |
                (down ? (e.key.repeat ? 0x40000000u : 0) : 0xC0000000u);
            g_keys[vk] = down ? 0x80 : 0;
            uint32_t msg = vk == 0x12 || (g_keys[0x12] && vk != 0x12) ? (down ? WM_SYSKEYDOWN : WM_SYSKEYUP) : (down ? WM_KEYDOWN : WM_KEYUP);
            post(w->tid, w->hwnd, msg, vk, lp);
            /* the characters TranslateMessage makes of keys SDL's text input leaves out: Backspace,
             * Tab, Enter, Escape (a name field ignored Backspace without them) */
            if (msg == WM_KEYDOWN && (vk == 0x08 || vk == 0x09 || vk == 0x0D || vk == 0x1B))
                post(w->tid, w->hwnd, WM_CHAR, vk, lp);
            break;
        }
        case SDL_EVENT_TEXT_INPUT:
        {
            w = wnd_of_sdl(e.text.windowID);
            if (!w)
                break;
            /* UTF-8 -> code page 1252 characters, one WM_CHAR each */
            for (const unsigned char* p = (const unsigned char*)e.text.text; *p;)
            {
                unsigned c = *p++;
                if (c >= 0x80)
                {
                    unsigned n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1, v = c & (0x3F >> n);
                    for (unsigned k = 0; k < n && (*p & 0xC0) == 0x80; ++k)
                        v = (v << 6) | (*p++ & 0x3F);
                    c = v <= 0xFF ? v : '?';
                }
                post(w->tid, w->hwnd, WM_CHAR, c, 1);
            }
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            w = wnd_of_sdl(e.motion.windowID);
            if (w)
            {
                int x, y;
                to_game(w, e.motion.x, e.motion.y, &x, &y);
                g_mouse_wnd = w->hwnd, g_mouse_x = x, g_mouse_y = y;
                post(w->tid, w->hwnd, WM_MOUSEMOVE, mouse_keys(),
                    ((uint32_t)(uint16_t)y << 16) | (uint16_t)ui_unsqueeze_x(w, x, y));
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            w = wnd_of_sdl(e.button.windowID);
            if (!w)
                break;
            int down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            uint32_t msg = e.button.button == SDL_BUTTON_LEFT    ? (down ? WM_LBUTTONDOWN : WM_LBUTTONUP)
                         : e.button.button == SDL_BUTTON_RIGHT   ? (down ? WM_RBUTTONDOWN : WM_RBUTTONUP)
                         : e.button.button == SDL_BUTTON_MIDDLE ? (down ? WM_MBUTTONDOWN : WM_MBUTTONUP)
                                                                 : 0;
            if (!msg)
                break;
            int bx, by;
            to_game(w, e.button.x, e.button.y, &bx, &by);
            g_mouse_wnd = w->hwnd, g_mouse_x = bx, g_mouse_y = by;
            /* VK_LBUTTON, VK_RBUTTON, VK_MBUTTON: what GetAsyncKeyState answers for the buttons */
            g_keys[e.button.button == SDL_BUTTON_LEFT ? 1 : e.button.button == SDL_BUTTON_RIGHT ? 2 : 4] = down ? 0x80 : 0;
            uint32_t lp = ((uint32_t)(uint16_t)by << 16) | (uint16_t)ui_unsqueeze_x(w, bx, by);
            g_mouse_held = (g_keys[1] | g_keys[2] | g_keys[4]) != 0;
            post(w->tid, w->hwnd, msg, mouse_keys(), lp);
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            w = wnd_of_sdl(e.wheel.windowID);
            if (w)
            {
                int x, y;
                to_game(w, e.wheel.mouse_x, e.wheel.mouse_y, &x, &y);
                post(w->tid, w->hwnd, WM_MOUSEWHEEL, ((uint32_t)(uint16_t)(int16_t)(e.wheel.y * 120) << 16),
                    ((uint32_t)(uint16_t)y << 16) | (uint16_t)x);
            }
            break;
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            /* Cmd+Q, the Dock's Quit, Ctrl+C, the window's close button: the player leaving. FFXI
             * only leaves from its own menus (its window procedure ignores WM_CLOSE), so the host
             * ends the run here; nothing is lost - the registry is saved as the game changes it.
             * In the world the host logs out first (the game's /shutdown), so the server is not left
             * holding the character: a close while that runs ends the run at once. */
            if (g_close_handler && g_close_handler())
                break;
            rt_log("[recomp] quit\n");
            fflush(NULL);
            _Exit(0);
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        {
            w = wnd_of_sdl(e.window.windowID);
            if (!w || scripted) /* a scripted run stays active, its window in the background */
                break;
            int on = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            post(w->tid, w->hwnd, WM_ACTIVATEAPP, (uint32_t)on, 0);
            post(w->tid, w->hwnd, WM_ACTIVATE, on ? 1u : 0u, 0);
            post(w->tid, w->hwnd, on ? WM_SETFOCUS : WM_KILLFOCUS, 0, 0);
            if (on)
                g_focus = w->hwnd;
            else
            {
                memset(g_keys, 0, sizeof g_keys);
                g_steer_l = g_steer_r = 0; /* the shell re-applies its steering on the next move */
                input_release_all();
            }
            break;
        }
        case SDL_EVENT_WINDOW_RESIZED:
            w = wnd_of_sdl(e.window.windowID);
            if (w)
            {
                note_shown(w);
                g_pres.dirty = g_pres.px != NULL;
                /* a window the player sized: the launcher remembers it for next time */
                if (w == main_wnd() && !(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN))
                {
                    printf("@launcher window-size %d %d\n", e.window.data1, e.window.data2);
                    fflush(stdout);
                }
            }
            break;
        case SDL_EVENT_WINDOW_MOVED:
            w = wnd_of_sdl(e.window.windowID);
            if (w && !(windowed() && w == main_wnd())) /* shown in a window, the game's stays at 0,0 */
            {
                w->x = e.window.data1;
                w->y = e.window.data2;
                post(w->tid, w->hwnd, WM_MOVE, 0, ((uint32_t)(uint16_t)w->y << 16) | (uint16_t)w->x);
            }
            break;
        default: break;
        }
    }
    if (g_pres.dirty && on_window_thread() && rt_monotonic_ns() - g_pres.last_ns >= 8000000u)
        pres_draw();
}

void user32_pump_once(void) { pump(); }

int user32_is_fullscreen(void)
{
    Wnd* w = main_wnd();
    return w && w->sdl && (SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN) != 0;
}

/* --- window shims ---------------------------------------------------------------------------------- */
static void sh_RegisterClassA(Guest* g)
{
    uint32_t wc = ARG(0);
    const char* name = (const char*)GUEST_PTR(rd32(wc + 36));
    for (int i = 0; i < MAX_CLASSES; ++i)
        if (!g_classes[i].name[0])
        {
            snprintf(g_classes[i].name, sizeof g_classes[i].name, "%s", name);
            g_classes[i].wndproc = rd32(wc + 4);
            RET(0xC000u + (uint32_t)i, 1);
        }
    RET(0, 1);
}

static void sh_UnregisterClassA(Guest* g)
{
    for (int i = 0; i < MAX_CLASSES; ++i)
        if (!strcmp(g_classes[i].name, ARGS(0)))
            g_classes[i].name[0] = 0;
    RET(1, 2);
}

/* No window frame here: the client area is the window. */
static void sh_AdjustWindowRectEx(Guest* g) { RET(1, 4); }
static void sh_AdjustWindowRect(Guest* g) { RET(1, 3); }

/* The window's frame from its style, as Windows would draw it (macOS; Windows does its own when the
 * window is made): a WS_POPUP without a caption (FFXI's borderless modes) has none, and one covering
 * the desktop is full screen - the desktop's own mode, no mode change (SDL's fullscreen with no
 * display mode), not a macOS Space. */
/* The size the player last gave the window (host64 --window-size, the launcher remembers it): the
 * game's window opens at it; 0 for the game's own size. */
static int g_window_pw, g_window_ph;

void user32_set_close_handler(int (*fn)(void)) { g_close_handler = fn; }

void user32_set_window_size(int w, int h)
{
    g_window_pw = w;
    g_window_ph = h;
}

/* A window with a frame can be resized, only at the game's shape: its frame is drawn at that shape
 * anyway, so the picture neither stretches nor needs bars, and the mouse maps straight through. */
static void make_resizable(Wnd* w, int on)
{
    if (!w->sdl)
        return;
    SDL_SetWindowResizable(w->sdl, on);
    int cw = w->w + (w == main_wnd() ? canvas_extra() : 0); /* the canvas's width */
    float a = on && w->h > 0 ? (float)cw / (float)w->h : 0.0f;
    /* not while full screen: SDL (3.4) puts a full-screen window back at its windowed size when its
     * aspect ratio is set, so the picture filled only the game's part of the screen, or less */
    if (!(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN))
        SDL_SetWindowAspectRatio(w->sdl, a, a);
}

/* the window the game made, at the size the player last gave it (within the desktop) */
static void restore_size(Wnd* w)
{
    if (g_window_pw < 320 || g_window_ph < 200 || w->h <= 0)
        return;
    uint32_t dw, dh, hz;
    host_desktop(&dw, &dh, &hz);
    int cw = w->w + (w == main_wnd() ? canvas_extra() : 0);
    int pw = g_window_pw, ph = (int)((float)pw * (float)w->h / (float)cw + 0.5f); /* the canvas's shape */
    if (dw && dh && (pw > (int)dw || ph > (int)dh))
        return;
    SDL_SetWindowSize(w->sdl, pw, ph);
    SDL_SetWindowPosition(w->sdl, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

static void apply_frame(Wnd* w)
{
#if defined(_WIN32)
    /* Windows: the window is made borderless when created, and placed where the game puts it */
    int popup = (w->style & 0x80000000u) && (w->style & 0x00C00000u) != 0x00C00000u;
    if (w->sdl && !popup && !w->fullscreen)
    {
        make_resizable(w, 1);
        restore_size(w);
    }
    return;
#else
    if (!w->sdl)
        return;
    int popup = (w->style & 0x80000000u) && (w->style & 0x00C00000u) != 0x00C00000u; /* WS_POPUP, no WS_CAPTION */
    uint32_t dw, dh, hz;
    user32_desktop_mode(&dw, &dh, &hz);
    int cover = popup && (uint32_t)w->w >= dw && (uint32_t)w->h >= dh, full = cover || w->fullscreen;
    if (full && windowed())
    {
        fit_window(w);
        SDL_SyncWindow(w->sdl);
        note_shown(w);
        return;
    }
    /* a macOS Space is only for a window with a frame: full screen hides it anyway */
    int spaces = SDL_GetHintBoolean(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, false);
    SDL_SetWindowBordered(w->sdl, !popup || (full && spaces));
    if (full)
        make_resizable(w, 0); /* before full screen (make_resizable) */
    SDL_SetWindowFullscreenMode(w->sdl, NULL);
    int fs_ok = SDL_SetWindowFullscreen(w->sdl, full);
    if (!full)
        make_resizable(w, !popup);
    if (!popup && !full)
        restore_size(w);
    if (getenv("EVN_TRACE_WINDOW"))
    {
        int pw = 0, ph = 0, qw = 0, qh = 0;
        if (full)
            SDL_SyncWindow(w->sdl);
        SDL_GetWindowSize(w->sdl, &pw, &ph);
        SDL_GetWindowSizeInPixels(w->sdl, &qw, &qh);
        rt_log("[window] %d x %d%s%s (the screen %u x %u): %s%s%s; now %d x %d points, %d x %d pixels, flags %llx%s\n",
               w->w, w->h, popup ? ", a popup" : "", w->fullscreen ? ", full screen asked" : "", dw, dh,
               full ? "full screen" : "a window", fs_ok ? "" : ", refused: ", fs_ok ? "" : SDL_GetError(), pw, ph,
               qw, qh, (unsigned long long)SDL_GetWindowFlags(w->sdl), SDL_IsMainThread() ? "" : " (not the main thread)");
    }
#endif
}

void user32_set_fullscreen(uint32_t hwnd, int on)
{
    Wnd* w = wnd(hwnd);
    if (!w)
        return;
    w->fullscreen = on != 0;
    apply_frame(w);
}

/* CreateWindowExA(ex, class, title, style, x, y, w, h, parent, menu, instance, param) */
static void sh_CreateWindowExA(Guest* g)
{
    const char* cls = ARGS(1);
    uint32_t proc = 0;
    for (int i = 0; i < MAX_CLASSES; ++i)
        if (g_classes[i].name[0] && !strcmp(g_classes[i].name, cls))
            proc = g_classes[i].wndproc;
    Wnd* w = NULL;
    for (int i = 0; i < MAX_WINDOWS && !w; ++i)
        if (!g_wnds[i].used)
        {
            w = &g_wnds[i];
            memset(w, 0, sizeof *w);
            w->used = 1;
            w->hwnd = HWND_BASE + HWND_STRIDE * (uint32_t)i;
        }
    if (!proc || !w)
    {
        if (w)
            w->used = 0;
        RET(0, 12);
    }
    w->wndproc = proc;
    w->tid = gt_self()->tid;
    w->style = ARG(3);
    w->exstyle = ARG(0);
    if (ARG(2))
        snprintf(w->title, sizeof w->title, "%s", ARGS(2));
    w->parent = ARG(8);
    w->id = (w->style & 0x40000000u) ? ARG(9) : 0; /* WS_CHILD: the menu argument is the control ID */
    w->x = (int32_t)ARG(4) == (int32_t)0x80000000 ? 0 : (int32_t)ARG(4);
    w->y = (int32_t)ARG(5) == (int32_t)0x80000000 ? 0 : (int32_t)ARG(5);
    w->w = (int32_t)ARG(6) == (int32_t)0x80000000 ? 640 : (int32_t)ARG(6);
    w->h = (int32_t)ARG(7) == (int32_t)0x80000000 ? 480 : (int32_t)ARG(7);
    sdl_up();
    /* A WS_POPUP window with no caption (the game's full-screen and borderless windowed modes) has no
     * frame here either, and goes where the game puts it: at its size, borderless full screen. */
    int popup = (w->style & 0x80000000u) && !(w->style & 0x00C00000u);
    (void)popup;
    if (g_adopt && !ARG(8)) /* no parent: the game's main window */
    {
        w->sdl = g_adopt;
        g_adopt = NULL;
        SDL_SetWindowTitle(w->sdl, ARG(2) ? ARGS(2) : "");
        SDL_SetWindowSize(w->sdl, to_points(w->w), to_points(w->h));
    }
    else
    {
        /* the screen's own pixels always: without high resolution the game's picture is enlarged to
         * them here, sharply (pres_draw), rather than by the system, which blurs it */
        SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | gfx_window_flags() | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(_WIN32)
        if (popup)
            flags |= SDL_WINDOW_BORDERLESS;
#endif
        w->sdl = SDL_CreateWindow(ARG(2) ? ARGS(2) : "", to_points(w->w), to_points(w->h), flags);
    }
    apply_frame(w);
    if (!w->sdl)
        rt_log("[recomp] SDL_CreateWindow: %s\n", SDL_GetError());
#if defined(_WIN32)
    else if (popup)
        SDL_SetWindowPosition(w->sdl, w->x, w->y);
#endif

    /* WM_NCCREATE / WM_CREATE with a CREATESTRUCTA, as Windows sends them */
    uint32_t cs = gheap_alloc(48, 1);
    uint32_t v[12] = { ARG(11), ARG(10), ARG(9), ARG(8), (uint32_t)w->h, (uint32_t)w->w, (uint32_t)w->y, (uint32_t)w->x,
                       ARG(3), ARG(2), ARG(1), ARG(0) };
    for (int i = 0; i < 12; ++i)
        wr32(cs + 4 * (uint32_t)i, v[i]);
    uint32_t hwnd = w->hwnd;
    if (!call_wndproc(w, WM_NCCREATE, 0, cs) || call_wndproc(w, WM_CREATE, 0, cs) == 0xFFFFFFFFu)
    {
        gheap_free(cs);
        if (w->sdl)
            SDL_DestroyWindow(w->sdl);
        w->used = 0;
        RET(0, 12);
    }
    gheap_free(cs);
    call_wndproc(w, WM_SIZE, 0, ((uint32_t)(uint16_t)w->h << 16) | (uint16_t)w->w);
    call_wndproc(w, WM_MOVE, 0, ((uint32_t)(uint16_t)w->y << 16) | (uint16_t)w->x);
    if (w->style & 0x10000000u) /* WS_VISIBLE: shown and activated, as Windows does */
        show_window(w, 1);
    RET(hwnd, 12);
}

static void destroy(Wnd* w)
{
    call_wndproc(w, WM_DESTROY, 0, 0);
    call_wndproc(w, WM_NCDESTROY, 0, 0);
    if (w->sdl && w->sdl == g_pres.win)
        pres_drop();
    if (w->sdl)
        SDL_DestroyWindow(w->sdl);
    if (g_focus == w->hwnd)
        g_focus = 0;
    w->used = 0;
}

static void sh_DestroyWindow(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (w)
        destroy(w);
    RET(w != NULL, 1);
}

static void sh_DefWindowProcA(Guest* g)
{
    uint32_t msg = ARG(1);
    Wnd* w = wnd(ARG(0));
    switch (msg)
    {
    case WM_NCCREATE: RET(1, 4);
    case WM_ERASEBKGND: RET(1, 4);
    case WM_CLOSE:
        if (w)
            destroy(w);
        RET(0, 4);
    case WM_SYSCOMMAND:
        if ((ARG(2) & 0xFFF0u) == 0xF060u && w) /* SC_CLOSE */
            post(w->tid, w->hwnd, WM_CLOSE, 0, 0);
        RET(0, 4);
    default: RET(0, 4);
    }
}

static void sh_ShowWindow(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    RET((uint32_t)show_window(w, ARG(1) != 0), 2); /* SW_HIDE = 0 */
}

/* shows and activates (or hides) a window, with the messages Windows sends; returns whether it was visible */
static int show_window(Wnd* w, int show)
{
    int was = w->visible;
    if (show && !was)
    {
        if (w->sdl)
        {
            SDL_ShowWindow(w->sdl);
            SDL_RaiseWindow(w->sdl);
            SDL_StartTextInput(w->sdl);
        }
        call_wndproc(w, WM_SHOWWINDOW, 1, 0);
        call_wndproc(w, WM_ACTIVATEAPP, 1, 0);
        call_wndproc(w, WM_ACTIVATE, 1, 0);
        call_wndproc(w, WM_SETFOCUS, 0, 0);
        g_focus = w->hwnd;
    }
    else if (!show && was && w->sdl)
        SDL_HideWindow(w->sdl);
    w->visible = show;
    return was;
}

static void sh_UpdateWindow(Guest* g) { RET(1, 1); }

static void write_rect(uint32_t p, int l, int t, int r, int b)
{
    wr32(p, (uint32_t)l);
    wr32(p + 4, (uint32_t)t);
    wr32(p + 8, (uint32_t)r);
    wr32(p + 12, (uint32_t)b);
}

static void sh_GetWindowRect(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    write_rect(ARG(1), w->x, w->y, w->x + w->w, w->y + w->h);
    RET(1, 2);
}

static void sh_GetClientRect(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    write_rect(ARG(1), 0, 0, w->w, w->h);
    RET(1, 2);
}

static void sh_SetRect(Guest* g) { write_rect(ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4)); RET(1, 5); }

static void sh_ClientToScreen(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (w)
    {
        wr32(ARG(1), rd32(ARG(1)) + (uint32_t)w->x);
        wr32(ARG(1) + 4, rd32(ARG(1) + 4) + (uint32_t)w->y);
    }
    RET(w != NULL, 2);
}

static void sh_ScreenToClient(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (w)
    {
        wr32(ARG(1), rd32(ARG(1)) - (uint32_t)w->x);
        wr32(ARG(1) + 4, rd32(ARG(1) + 4) - (uint32_t)w->y);
    }
    RET(w != NULL, 2);
}

static void sh_GetCursorPos(Guest* g)
{
    float x = 0, y = 0;
    Wnd* w = wnd(g_focus);
    if (w && g_mouse_wnd == w->hwnd)
    {
        /* the cursor as the window's own motion events last placed it (scripted input included) */
        wr32(ARG(0), (uint32_t)(int32_t)(w->x + ui_unsqueeze_x(w, g_mouse_x, g_mouse_y)));
        wr32(ARG(0) + 4, (uint32_t)(int32_t)(w->y + g_mouse_y));
        RET(1, 1);
    }
    if (w && w->sdl && (w->sw || w->sh))
    {
        /* shown at another size: where the cursor is over the window, in the game's w x h */
        int gx, gy;
        SDL_GetMouseState(&x, &y);
        to_game(w, x, y, &gx, &gy);
        x = (float)(w->x + gx), y = (float)(w->y + gy);
    }
    else if (g_sdl_up)
        SDL_GetGlobalMouseState(&x, &y);
    if (w && x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h)
        x = (float)(w->x + ui_unsqueeze_x(w, (int)x - w->x, (int)y - w->y));
    wr32(ARG(0), (uint32_t)(int32_t)x);
    wr32(ARG(0) + 4, (uint32_t)(int32_t)y);
    RET(1, 1);
}

static void sh_GetSystemMetrics(Guest* g)
{
    uint32_t sw, sh, hz;
    user32_desktop_mode(&sw, &sh, &hz);
    int32_t cx = (int32_t)sw, cy = (int32_t)sh;
    switch (ARG(0))
    {
    case 0:  /* SM_CXSCREEN */
    case 78: /* SM_CXVIRTUALSCREEN */
    case 16: /* SM_CXFULLSCREEN */
        RET((uint32_t)cx, 1);
    case 1:
    case 79:
    case 17:
        RET((uint32_t)cy, 1);
    case 4: RET(23, 1);     /* SM_CYCAPTION */
    case 5:
    case 6: RET(1, 1);      /* SM_CXBORDER, SM_CYBORDER */
    case 7:
    case 8: RET(3, 1);      /* SM_CXFIXEDFRAME */
    case 32:
    case 33: RET(4, 1);     /* SM_CXFRAME */
    case 11:
    case 12: RET(32, 1);    /* SM_CXICON */
    case 13:
    case 14: RET(32, 1);    /* SM_CXCURSOR */
    case 15: RET(20, 1);    /* SM_CYMENU */
    case 43: RET(3, 1);     /* SM_CMOUSEBUTTONS */
    case 80: RET(1, 1);     /* SM_CMONITORS */
    default: RET(0, 1);
    }
}

static void sh_GetSystemMenu(Guest* g) { RET(0, 2); }
static void sh_InsertMenuItemA(Guest* g) { RET(0, 4); }

/* LoadStringA(instance, id, buf, n): RT_STRING block (id >> 4) + 1, entry id & 15 */
static void sh_LoadStringA(Guest* g)
{
    uint32_t id = ARG(1), buf = ARG(2);
    int32_t n = (int32_t)ARG(3);
    uint32_t size = 0, block = pe_resource(ARG(0), 6, (id >> 4) + 1, &size);
    if (!block || n <= 0)
        RET(0, 4);
    uint32_t p = block;
    for (uint32_t i = 0; i < (id & 15); ++i)
        p += 2 + 2 * rd16(p);
    uint32_t len = rd16(p), o = 0;
    for (; o < len && o + 1 < (uint32_t)n; ++o)
    {
        uint16_t c = rd16(p + 2 + 2 * o);
        wr8(buf + o, c > 0xFF ? '?' : (uint8_t)c);
    }
    wr8(buf + o, 0);
    RET(o, 4);
}

/* icons and cursors: opaque handles; the game only hands them back */
static uint32_t g_cursor = 0x00030001u;
static int g_cursor_count;
static void sh_LoadIconA(Guest* g) { RET(0x00020001u, 2); }
static void sh_LoadCursorA(Guest* g) { RET(0x00030001u, 2); }
static void sh_LoadCursorFromFileA(Guest* g) { RET(0x00030002u, 1); }
static void sh_SetCursor(Guest* g) { uint32_t old = g_cursor; g_cursor = ARG(0); RET(old, 1); }

static int g_cursor_shell; /* the pointer is over the shell's own (user32_shell_cursor) */

static void apply_cursor(void)
{
    if (!g_sdl_up)
        return;
    if (g_cursor_count >= 0 || g_cursor_shell)
        SDL_ShowCursor();
    else
        SDL_HideCursor();
}

static void sh_ShowCursor(Guest* g)
{
    g_cursor_count += ARG(0) ? 1 : -1;
    apply_cursor();
    RET((uint32_t)g_cursor_count, 1);
}

void user32_shell_cursor(int on)
{
    if (on != g_cursor_shell)
        g_cursor_shell = on, apply_cursor();
}

/* The low-level keyboard hook (it keeps the Windows key from leaving the game): never called here. */
static void sh_SetWindowsHookExA(Guest* g) { RET(0x00040001u, 4); }
static void sh_UnhookWindowsHookEx(Guest* g) { RET(1, 1); }
static void sh_CallNextHookEx(Guest* g) { RET(0, 4); }

static void sh_GetKeyboardState(Guest* g)
{
    uint8_t* s = ARGP(0);
    memcpy(s, g_keys, 256);
    if (g_steer_l)
        s[0x25] |= 0x80;
    if (g_steer_r)
        s[0x27] |= 0x80;
    RET(1, 1);
}

static void sh_GetKeyState(Guest* g) { RET(vk_down(ARG(0) & 0xFF) ? 0xFFFF8000u : 0, 1); }
static void sh_GetAsyncKeyState(Guest* g) { RET(vk_down(ARG(0) & 0xFF) ? 0x8000u : 0, 1); }
static void sh_GetKeyboardLayout(Guest* g) { RET(0x04090409u, 1); } /* US English */

static void sh_GetForegroundWindow(Guest* g) { RET(g_focus, 0); }
static void sh_GetFocus(Guest* g) { RET(g_focus, 0); }
static void sh_SetFocus(Guest* g) { uint32_t old = g_focus; g_focus = ARG(0); RET(old, 1); }
static void sh_SetForegroundWindow(Guest* g) { RET(1, 1); }
static void sh_IsWindow(Guest* g) { RET(wnd(ARG(0)) != NULL, 1); }
static void sh_IsIconic(Guest* g) { RET(0, 1); }
static void sh_IsWindowVisible(Guest* g) { Wnd* w = wnd(ARG(0)); RET(w && w->visible, 1); }

/* --- messages ----------------------------------------------------------------------------------------- */
static void write_msg(uint32_t p, const Msg* m)
{
    wr32(p, m->hwnd);
    wr32(p + 4, m->message);
    wr32(p + 8, m->wparam);
    wr32(p + 12, m->lparam);
    wr32(p + 16, m->time);
    wr32(p + 20, (uint32_t)m->x);
    wr32(p + 24, (uint32_t)m->y);
}

/* PeekMessageA(msg, hwnd, min, max, remove) */
static void sh_PeekMessageA(Guest* g)
{
    pump();
    Msg m;
    if (!take(gt_self()->tid, ARG(1), ARG(2), ARG(3), (ARG(4) & 1) != 0, &m))
        RET(0, 5);
    write_msg(ARG(0), &m);
    RET(1, 5);
}

/* GetMessageA(msg, hwnd, min, max): waits; 0 for WM_QUIT */
static void sh_GetMessageA(Guest* g)
{
    Msg m;
    uint32_t tid = gt_self()->tid;
    for (;;)
    {
        pump();
        if (take(tid, ARG(1), ARG(2), ARG(3), 1, &m))
            break;
        gt_unlock();
        plat_sleep_ms(5);
        gt_lock();
    }
    write_msg(ARG(0), &m);
    RET(m.message != WM_QUIT, 4);
}

static void sh_TranslateMessage(Guest* g) { RET(0, 1); } /* WM_CHAR comes from SDL's text input */

static void sh_DispatchMessageA(Guest* g)
{
    uint32_t p = ARG(0);
    Wnd* w = wnd(rd32(p));
    RET(w ? call_wndproc(w, rd32(p + 4), rd32(p + 8), rd32(p + 12)) : 0, 1);
}

static void sh_SendMessageA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    RET(w ? call_wndproc(w, ARG(1), ARG(2), ARG(3)) : 0, 4);
}

static void sh_PostMessageA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    RET(w ? post(w->tid, w->hwnd, ARG(1), ARG(2), ARG(3)) : post(gt_self()->tid, 0, ARG(1), ARG(2), ARG(3)), 4);
}

static void sh_PostThreadMessageA(Guest* g) { RET(post(ARG(0), 0, ARG(1), ARG(2), ARG(3)), 4); }
static void sh_PostQuitMessage(Guest* g) { post(gt_self()->tid, 0, WM_QUIT, ARG(0), 0); RET(0, 1); }

static void sh_GetQueueStatus(Guest* g)
{
    pump();
    unsigned n = queued(gt_self()->tid);
    RET(n ? (ARG(0) << 16) | ARG(0) : 0, 1);
}

/* MsgWaitForMultipleObjects(n, handles, all, ms, wake): the handles, or a message in the queue */
static void sh_MsgWaitForMultipleObjects(Guest* g)
{
    uint32_t n = ARG(0), all = ARG(2), ms = ARG(3), hs[64];
    for (uint32_t i = 0; i < n && i < 64; ++i)
        hs[i] = rd32(ARG(1) + 4 * i);
    uint32_t tid = gt_self()->tid;
    uint64_t deadline = ms == 0xFFFFFFFFu ? ~0ull : rt_monotonic_ns() / 1000000u + ms;
    for (;;)
    {
        pump();
        if (queued(tid))
            RET(n, 5); /* WAIT_OBJECT_0 + n: input */
        uint64_t now = rt_monotonic_ns() / 1000000u;
        uint32_t slice = now >= deadline ? 0 : (uint32_t)(deadline - now < 10 ? deadline - now : 10);
        uint32_t r = n ? k_wait(hs, n, all != 0, slice) : K_WAIT_TIMEOUT;
        if (!n && slice)
        {
            gt_unlock();
            plat_sleep_ms(slice);
            gt_lock();
        }
        if (r != K_WAIT_TIMEOUT)
            RET(r, 5);
        if (now >= deadline)
            RET(K_WAIT_TIMEOUT, 5);
    }
}

/* --- WINMM timers ----------------------------------------------------------------------------------- */
static void sh_timeGetTime(Guest* g) { RET((uint32_t)(k32_game_ns() / 1000000u), 0); }
static void sh_timeBeginPeriod(Guest* g) { RET(0, 1); }
static void sh_timeEndPeriod(Guest* g) { RET(0, 1); }

static void sh_timeGetDevCaps(Guest* g)
{
    wr32(ARG(0), 1);          /* wPeriodMin */
    wr32(ARG(0) + 4, 1000000); /* wPeriodMax */
    RET(0, 2);
}

/* timeSetEvent(uDelay, uResolution, lpTimeProc, dwUser, fuEvent): a host thread per timer, calling
 * the guest's TimeProc(uTimerID, uMsg, dwUser, dw1, dw2) - or setting an event, for
 * TIME_CALLBACK_EVENT_SET - once (TIME_ONESHOT) or every uDelay ms (TIME_PERIODIC) */
typedef struct Timer
{
    volatile uint32_t live;
    uint32_t id, delay, proc, user, flags;
} Timer;

static Timer g_timers[16];

static void timer_thread(void* arg)
{
    Timer* t = (Timer*)arg;
    uint64_t next = rt_monotonic_ns() / 1000000u + t->delay;
    while (t->live)
    {
        uint64_t now = rt_monotonic_ns() / 1000000u;
        if (now < next)
        {
            plat_sleep_ms((uint32_t)(next - now < 5 ? next - now : 5));
            continue;
        }
        if (!t->live)
            break;
        if (t->flags & 0x10) /* TIME_CALLBACK_EVENT_SET */
            k_event_set(t->proc, 1);
        else if (t->flags & 0x20) /* TIME_CALLBACK_EVENT_PULSE */
            k_event_set(t->proc, 1);
        else
        {
            uint32_t a[5] = { t->id, 0, t->user, 0, 0 };
            guest_call(t->proc, 5, a);
        }
        if (!(t->flags & 1)) /* TIME_ONESHOT */
        {
            t->live = 0;
            break;
        }
        next += t->delay ? t->delay : 1;
    }
    gt_exit_self();
}

static void sh_timeSetEvent(Guest* g)
{
    for (uint32_t i = 0; i < 16; ++i)
        if (!g_timers[i].live)
        {
            Timer* t = &g_timers[i];
            t->id = i + 1, t->delay = ARG(0), t->proc = ARG(2), t->user = ARG(3), t->flags = ARG(4);
            t->live = 1;
            if (!plat_thread_start(timer_thread, t))
            {
                t->live = 0;
                RET(0, 5);
            }
            RET(t->id, 5);
        }
    RET(0, 5);
}

static void sh_timeKillEvent(Guest* g)
{
    uint32_t id = ARG(0);
    if (!id || id > 16 || !g_timers[id - 1].live)
        RET(97, 1); /* MMSYSERR_INVALPARAM */
    g_timers[id - 1].live = 0;
    RET(0, 1);
}

/* --- the rest of USER32 ---------------------------------------------------------------------------------- */
static void sh_GetWindowThreadProcessId(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (ARG(1))
        wr32(ARG(1), w ? 0x1000u : 0); /* the process id the TEB reports */
    RET(w ? w->tid : 0, 2);
}

/* keybd_event(bVk, bScan, dwFlags, dwExtraInfo): synthesised keys go through the queue */
static void sh_keybd_event(Guest* g)
{
    Wnd* w = wnd(g_focus);
    uint32_t vk = ARG(0) & 0xFF, up = ARG(2) & 2; /* KEYEVENTF_KEYUP */
    if (w && vk)
    {
        g_keys[vk] = up ? 0 : 0x80;
        post(w->tid, w->hwnd, up ? WM_KEYUP : WM_KEYDOWN, vk, 1u | (scan_of_vk(vk) & 0xFFu) << 16 | (up ? 0xC0000000u : 0));
    }
    RET(0, 4);
}

/* MapVirtualKeyA(uCode, uMapType): 0 VK->scan, 1 scan->VK, 2 VK->character, 3 scan->VK (left/right) */
static void sh_MapVirtualKeyA(Guest* g)
{
    uint32_t c = ARG(0);
    switch (ARG(1))
    {
    case 0: RET(scan_of_vk(c) & 0xFF, 2);
    case 1:
    case 3:
        for (uint32_t vk = 1; vk < 256; ++vk)
            if ((scan_of_vk(vk) & 0xFF) == c && !(scan_of_vk(vk) & 0x100))
                RET(vk, 2);
        RET(0, 2);
    case 2:
    {
        static const struct { uint8_t vk, ch; } oem[] = { { 0xBA, ';' }, { 0xBB, '=' }, { 0xBC, ',' }, { 0xBD, '-' },
            { 0xBE, '.' }, { 0xBF, '/' }, { 0xC0, '`' }, { 0xDB, '[' }, { 0xDC, '\\' }, { 0xDD, ']' }, { 0xDE, '\'' },
            { 0x20, ' ' }, { 0x0D, '\r' }, { 0x08, '\b' }, { 0x09, '\t' }, { 0x1B, 0x1B } };
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            RET(c, 2);
        for (size_t i = 0; i < sizeof oem / sizeof oem[0]; ++i)
            if (oem[i].vk == c)
                RET(oem[i].ch, 2);
        RET(0, 2);
    }
    default: RET(0, 2);
    }
}

/* FindWindowA(lpClassName, lpWindowName): only this process's windows exist */
static void sh_FindWindowA(Guest* g)
{
    const char* cls = ARG(0) && ARG(0) > 0xFFFF ? ARGS(0) : NULL;
    for (int i = 0; i < MAX_WINDOWS; ++i)
    {
        Wnd* w = &g_wnds[i];
        if (!w->used || !cls)
            continue;
        for (int c = 0; c < MAX_CLASSES; ++c)
            if (g_classes[c].wndproc == w->wndproc && !strcmp(g_classes[c].name, cls))
                RET(w->hwnd, 2);
    }
    RET(0, 2);
}

/* wsprintf's formatting: %[-#0][width][.prec][h|l]{c d i u x X s S p %}, no floating point, at
 * most 1024 characters. `args` walks the guest's argument list. */
static uint32_t guest_format(uint32_t out, uint32_t fmt, uint32_t args)
{
    char buf[1100];
    uint32_t o = 0;
    for (uint32_t f = fmt; rd8(f) && o < 1024;)
    {
        char c = (char)rd8(f++);
        if (c != '%')
        {
            buf[o++] = c;
            continue;
        }
        char spec[16] = "%";
        int s = 1, wide = 0;
        while (strchr("-#0", (char)rd8(f)) && rd8(f) && s < 4)
            spec[s++] = (char)rd8(f++);
        while (rd8(f) >= '0' && rd8(f) <= '9' && s < 8)
            spec[s++] = (char)rd8(f++);
        if (rd8(f) == '.')
            for (spec[s++] = (char)rd8(f++); rd8(f) >= '0' && rd8(f) <= '9' && s < 12;)
                spec[s++] = (char)rd8(f++);
        if (rd8(f) == 'l' || rd8(f) == 'h')
            wide = rd8(f++) == 'l' ? 1 : -1;
        char t = (char)rd8(f++);
        char piece[1100];
        piece[0] = 0;
        switch (t)
        {
        case '%': strcpy(piece, "%"); break;
        case 'c':
        case 'C':
            spec[s++] = 'c', spec[s] = 0;
            snprintf(piece, sizeof piece, spec, (int)(rd32(args) & 0xFF)), args += 4;
            break;
        case 'd':
        case 'i':
        case 'u':
        case 'x':
        case 'X':
            spec[s++] = t, spec[s] = 0;
            if (t == 'd' || t == 'i')
                snprintf(piece, sizeof piece, spec, (int)(int32_t)rd32(args));
            else
                snprintf(piece, sizeof piece, spec, (unsigned)rd32(args));
            args += 4;
            break;
        case 'p':
            snprintf(piece, sizeof piece, "%08X", rd32(args)), args += 4;
            break;
        case 's':
        case 'S':
        {
            char str[1025];
            uint32_t p = rd32(args), n = 0;
            args += 4;
            int w16 = t == 'S' ? wide >= 0 : wide == 1;
            if (!p)
                strcpy(str, "(null)");
            else
            {
                for (; n < 1024; ++n)
                {
                    uint32_t ch = w16 ? rd16(p + 2 * n) : rd8(p + n);
                    if (!ch)
                        break;
                    str[n] = (char)(ch > 0xFF ? '?' : ch);
                }
                str[n] = 0;
            }
            spec[s++] = 's', spec[s] = 0;
            snprintf(piece, sizeof piece, spec, str);
            break;
        }
        default:
            piece[0] = t, piece[1] = 0;
            break;
        }
        for (const char* p = piece; *p && o < 1024; ++p)
            buf[o++] = *p;
    }
    for (uint32_t i = 0; i < o; ++i)
        wr8(out + i, (uint8_t)buf[i]);
    wr8(out + o, 0);
    return o;
}

static void sh_wsprintfA(Guest* g) { RETC(guest_format(ARG(0), ARG(1), g->esp + 12)); } /* cdecl, varargs */
static void sh_wvsprintfA(Guest* g) { RET(guest_format(ARG(0), ARG(1), ARG(2)), 3); }

static uint32_t g_next_message = 0xC100;
static struct
{
    char name[64];
    uint32_t id;
} g_messages[32];

static void sh_RegisterWindowMessageA(Guest* g)
{
    for (int i = 0; i < 32; ++i)
        if (g_messages[i].id && !strcmp(g_messages[i].name, ARGS(0)))
            RET(g_messages[i].id, 1);
    for (int i = 0; i < 32; ++i)
        if (!g_messages[i].id)
        {
            snprintf(g_messages[i].name, sizeof g_messages[i].name, "%s", ARGS(0));
            g_messages[i].id = g_next_message++;
            RET(g_messages[i].id, 1);
        }
    RET(0, 1);
}

static void sh_RemoveMenu(Guest* g) { RET(1, 3); }
static void sh_AttachThreadInput(Guest* g) { RET(1, 3); }

static void sh_SetCursorPos(Guest* g)
{
    if (g_sdl_up)
        SDL_WarpMouseGlobal((float)(int32_t)ARG(0), (float)(int32_t)ARG(1));
    RET(1, 2);
}

/* the clipboard: text only (CF_TEXT, code page 1252), into the host's clipboard as UTF-8 */
static void sh_OpenClipboard(Guest* g) { RET(1, 1); }
static void sh_EmptyClipboard(Guest* g) { RET(1, 0); }
static void sh_CloseClipboard(Guest* g) { RET(1, 0); }

static void sh_SetClipboardData(Guest* g)
{
    if (ARG(0) == 1 && ARG(1)) /* CF_TEXT; the handle is GlobalAlloc's pointer */
    {
        char utf8[4096];
        size_t o = 0;
        for (uint32_t p = ARG(1); rd8(p) && o + 3 < sizeof utf8; ++p)
        {
            uint8_t c = rd8(p);
            if (c < 0x80)
                utf8[o++] = (char)c;
            else
                utf8[o++] = (char)(0xC0 | c >> 6), utf8[o++] = (char)(0x80 | (c & 0x3F));
        }
        utf8[o] = 0;
        sdl_up();
        SDL_SetClipboardText(utf8);
    }
    RET(ARG(1), 2);
}

/* SystemParametersInfoA(uiAction, uiParam, pvParam, fWinIni) */
static void sh_SystemParametersInfoA(Guest* g)
{
    uint32_t p = ARG(2);
    switch (ARG(0))
    {
    case 0x0030: /* SPI_GETWORKAREA */
    {
        uint32_t w, h, hz;
        user32_desktop_mode(&w, &h, &hz);
        write_rect(p, 0, 0, (int)w, (int)h);
        break;
    }
    case 0x0010: /* SPI_GETSCREENSAVEACTIVE */
    case 0x0044: /* SPI_GETSCREENREADER */
        if (p)
            wr32(p, 0);
        break;
    case 0x0032: /* SPI_GETFILTERKEYS, SPI_GETTOGGLEKEYS, SPI_GETSTICKYKEYS: {cbSize, dwFlags, ...}: off */
    case 0x0034:
    case 0x003A:
        if (p)
            wr32(p + 4, 0);
        break;
    default: break; /* the SET actions: accepted */
    }
    RET(1, 4);
}

/* WINDOWPLACEMENT {length, flags, showCmd, ptMinPosition, ptMaxPosition, rcNormalPosition} */
static void sh_GetWindowPlacement(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    uint32_t p = ARG(1);
    wr32(p + 4, 0);
    wr32(p + 8, w->visible ? 1 : 0); /* SW_SHOWNORMAL / SW_HIDE */
    for (uint32_t i = 12; i < 28; i += 4)
        wr32(p + i, 0xFFFFFFFFu);
    write_rect(p + 28, w->x, w->y, w->x + w->w, w->y + w->h);
    RET(1, 2);
}


/* A window moved or resized (MoveWindow, SetWindowPos): WM_MOVE and WM_SIZE only for what changed,
 * as Windows sends them - a window procedure that answers WM_SIZE by setting its own rect again
 * (EV Nova's does) would otherwise never stop. */
static void move_window(Wnd* w, int32_t x, int32_t y, int32_t cx, int32_t cy)
{
    int moved = x != w->x || y != w->y, sized = cx != w->w || cy != w->h;
    w->x = x, w->y = y, w->w = cx, w->h = cy;
    if (w->sdl && sized && windowed() && w == main_wnd())
    {
        fit_window(w); /* shown in a window: only its shape follows the game's */
        SDL_SyncWindow(w->sdl);
        note_shown(w);
    }
    else if (w->sdl && (moved || sized))
    {
        SDL_SetWindowPosition(w->sdl, to_points(w->x), to_points(w->y));
        SDL_SetWindowSize(w->sdl, to_points(w->w), to_points(w->h));
        apply_frame(w);
    }
    if (moved)
        call_wndproc(w, WM_MOVE, 0, ((uint32_t)(uint16_t)w->y << 16) | (uint16_t)w->x);
    if (sized)
        call_wndproc(w, WM_SIZE, 0, ((uint32_t)(uint16_t)w->h << 16) | (uint16_t)w->w);
}

/* MoveWindow(hWnd, X, Y, nWidth, nHeight, bRepaint) */
static void sh_MoveWindow(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 6);
    move_window(w, (int32_t)ARG(1), (int32_t)ARG(2), (int32_t)ARG(3), (int32_t)ARG(4));
    RET(1, 6);
}

/* GDI, with GetDC / ReleaseDC / DrawTextA / FillRect: gdi32.c */

/* --- IMM32: the US client with no IME: a context that is never open ----------------------------------------- */
static void sh_ImmGetContext(Guest* g) { RET(0x00070001u, 1); }
static void sh_ImmReleaseContext(Guest* g) { RET(1, 2); }
static void sh_ImmGetOpenStatus(Guest* g) { RET(0, 1); }
static void sh_ImmSetOpenStatus(Guest* g) { RET(1, 2); }
static void sh_ImmNotifyIME(Guest* g) { RET(1, 4); }
static void sh_ImmSetCandidateWindow(Guest* g) { RET(1, 2); }
static void sh_ImmSetCompositionWindow(Guest* g) { RET(1, 2); }
static void sh_ImmGetCandidateListA(Guest* g) { RET(0, 4); }
static void sh_ImmGetCandidateListCountA(Guest* g) { if (ARG(1)) wr32(ARG(1), 0); RET(0, 2); }
static void sh_ImmGetCompositionStringA(Guest* g) { RET(0, 4); }
static void sh_ImmSetCompositionStringA(Guest* g) { RET(0, 6); }
static void sh_ImmSetConversionStatus(Guest* g) { RET(1, 3); }
static void sh_ImmGetDescriptionA(Guest* g) { RET(0, 3); }
static void sh_ImmGetVirtualKey(Guest* g) { RET(0, 1); }

static void sh_ImmGetConversionStatus(Guest* g)
{
    if (ARG(1))
        wr32(ARG(1), 0);
    if (ARG(2))
        wr32(ARG(2), 0);
    RET(1, 3);
}

/* --- ffxivgame.exe: the Ex and W forms, and what FFXI never called ---------------------------------- */

/* A guest UTF-16 string as a new guest ASCII string (non-ASCII as '?'); 0 for NULL or an atom. */
static uint32_t w_ascii(uint32_t w)
{
    if (w < 0x10000u)
        return 0;
    char s[512];
    size_t k = 0;
    for (uint32_t i = 0; k + 1 < sizeof s; ++i)
    {
        uint32_t c = rd16(w + 2u * i);
        if (!c)
            break;
        s[k++] = (char)(c < 128 ? c : '?');
    }
    s[k] = 0;
    return gheap_strdup(s);
}

/* WNDCLASSEX: cbSize first, so lpfnWndProc at +8 and lpszClassName at +40. */
static uint32_t register_class(const char* name, uint32_t wndproc)
{
    for (int i = 0; i < MAX_CLASSES; ++i)
        if (!g_classes[i].name[0])
        {
            snprintf(g_classes[i].name, sizeof g_classes[i].name, "%s", name);
            g_classes[i].wndproc = wndproc;
            return 0xC000u + (uint32_t)i;
        }
    return 0;
}

static void sh_RegisterClassExA(Guest* g)
{
    uint32_t wc = ARG(0);
    RET(register_class((const char*)GUEST_PTR(rd32(wc + 40)), rd32(wc + 8)), 1);
}

static void sh_RegisterClassExW(Guest* g)
{
    uint32_t wc = ARG(0), name = w_ascii(rd32(wc + 40));
    uint32_t atom = register_class(name ? (const char*)GUEST_PTR(name) : "", rd32(wc + 8));
    if (name)
        gheap_free(name);
    RET(atom, 1);
}

/* CreateWindowExW: the class (a name or an atom) and title as ASCII, then the A form. */
static void sh_CreateWindowExW(Guest* g)
{
    uint32_t cls = ARG(1), title = ARG(2);
    uint32_t cls_a = cls < 0x10000u ? (cls >= 0xC000u && cls - 0xC000u < MAX_CLASSES ? gheap_strdup(g_classes[cls - 0xC000u].name) : 0)
                                    : w_ascii(cls);
    uint32_t title_a = w_ascii(title);
    wr32(g->esp + 8, cls_a);
    wr32(g->esp + 12, title_a ? title_a : gheap_strdup(""));
    sh_CreateWindowExA(g); /* pops the 12 arguments; the strings stay with the window's name */
}

static void sh_DefWindowProcW(Guest* g) { sh_DefWindowProcA(g); }
static void sh_PeekMessageW(Guest* g) { sh_PeekMessageA(g); }
static void sh_DispatchMessageW(Guest* g) { sh_DispatchMessageA(g); }

static void sh_SetWindowTextW(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    uint32_t t = w_ascii(ARG(1));
    if (w && w->sdl && t)
        SDL_SetWindowTitle(w->sdl, (const char*)GUEST_PTR(t));
    if (t)
        gheap_free(t);
    RET(1, 2);
}

/* SetWindowLongA(hwnd, index, value): returns the previous value. */
/* --- COMCTL32 window subclassing (ordinals 410-413) ------------------------------------------------- */

/* SetWindowSubclass(hwnd, proc, id, ref) */
static void sh_SetWindowSubclass(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w || !ARG(1))
        RET(0, 4);
    for (int i = 0; i < w->nsub; ++i)
        if (w->sub[i].proc == ARG(1) && w->sub[i].id == ARG(2))
        {
            w->sub[i].ref = ARG(3);
            RET(1, 4);
        }
    if (w->nsub == 8)
        RET(0, 4);
    w->sub[w->nsub].proc = ARG(1), w->sub[w->nsub].id = ARG(2), w->sub[w->nsub].ref = ARG(3);
    w->nsub++;
    RET(1, 4);
}

/* GetWindowSubclass(hwnd, proc, id, *ref) */
static void sh_GetWindowSubclass(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    for (int i = 0; w && i < w->nsub; ++i)
        if (w->sub[i].proc == ARG(1) && w->sub[i].id == ARG(2))
        {
            if (ARG(3))
                wr32(ARG(3), w->sub[i].ref);
            RET(1, 4);
        }
    RET(0, 4);
}

/* RemoveWindowSubclass(hwnd, proc, id) */
static void sh_RemoveWindowSubclass(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    for (int i = 0; w && i < w->nsub; ++i)
        if (w->sub[i].proc == ARG(1) && w->sub[i].id == ARG(2))
        {
            memmove(&w->sub[i], &w->sub[i + 1], sizeof w->sub[0] * (size_t)(w->nsub - i - 1));
            w->nsub--;
            if (t_sub_wnd == w && t_sub_level >= i)
                t_sub_level--; /* a subclass removing itself while it runs */
            RET(1, 3);
        }
    RET(0, 3);
}

/* DefSubclassProc(hwnd, msg, wParam, lParam): the next subclass down, or the window procedure */
static void sh_DefSubclassProc(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 4);
    int level = (t_sub_wnd == w ? t_sub_level : w->nsub) - 1;
    RET(call_chain(w, level, ARG(1), ARG(2), ARG(3)), 4);
}

/* GetWindowLongA(hwnd, index) */
static void sh_GetWindowLongA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    switch ((int32_t)ARG(1))
    {
    case -4: RET(w->wndproc, 2);  /* GWL_WNDPROC */
    case -6: RET(0x00400000u, 2); /* GWL_HINSTANCE: the exe */
    case -16: RET(w->style, 2);   /* GWL_STYLE */
    case -20: RET(w->exstyle, 2); /* GWL_EXSTYLE */
    case -21: RET(w->userdata, 2); /* GWL_USERDATA */
    default: RET(0, 2);
    }
}

static void sh_SetWindowLongA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    int32_t idx = (int32_t)ARG(1);
    uint32_t v = ARG(2), old = 0;
    if (!w)
        RET(0, 3);
    switch (idx)
    {
    case -4: /* GWL_WNDPROC: subclassing */
        old = w->wndproc, w->wndproc = v;
        break;
    case -16: /* GWL_STYLE */
        old = w->style, w->style = v;
        apply_frame(w);
        break;
    case -20: /* GWL_EXSTYLE */
        old = w->exstyle, w->exstyle = v;
        break;
    case -21: /* GWL_USERDATA */
        old = w->userdata, w->userdata = v;
        break;
    default: break; /* the rest: kept by nobody */
    }
    RET(old, 3);
}

/* SetWindowPos(hwnd, after, x, y, cx, cy, flags) */
static void sh_SetWindowPos(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    uint32_t flags = ARG(6);
    if (!w)
        RET(0, 7);
    int x = (flags & 0x2) ? w->x : (int32_t)ARG(2), y = (flags & 0x2) ? w->y : (int32_t)ARG(3);
    int cx = (flags & 0x1) ? w->w : (int32_t)ARG(4), cy = (flags & 0x1) ? w->h : (int32_t)ARG(5);
    if (!(flags & 0x1) || !(flags & 0x2))
        move_window(w, x, y, cx, cy);
    if (flags & 0x40) /* SWP_SHOWWINDOW */
        show_window(w, 1);
    if (flags & 0x80) /* SWP_HIDEWINDOW */
        show_window(w, 0);
    RET(1, 7);
}

static uint32_t g_capture;
static void sh_SetCapture(Guest* g) { uint32_t o = g_capture; g_capture = ARG(0); RET(o, 1); }
static void sh_ReleaseCapture(Guest* g) { g_capture = 0; RET(1, 0); }
static void sh_GetActiveWindow(Guest* g) { Wnd* w = main_wnd(); RET(w ? w->hwnd : 0, 0); }
static void sh_SetActiveWindow(Guest* g) { Wnd* w = main_wnd(); RET(w ? w->hwnd : 0, 1); }
static void sh_GetDesktopWindow(Guest* g) { RET(0x00010010u, 0); }
static void sh_EnumWindows(Guest* g) { RET(1, 2); } /* no other windows to report */
static void sh_GetProcessWindowStation(Guest* g) { RET(0x57A70001u, 0); }

/* GetUserObjectInformationW(h, index, buf, len, needed*): UOI_FLAGS says the station is visible
 * (a service would have no desktop). */
static void sh_GetUserObjectInformationW(Guest* g)
{
    if (ARG(1) == 1 && ARG(3) >= 12) /* UOI_FLAGS: fInherit, fReserved, dwFlags */
    {
        wr32(ARG(2), 0);
        wr32(ARG(2) + 4, 0);
        wr32(ARG(2) + 8, 1); /* WSF_VISIBLE */
        if (ARG(4))
            wr32(ARG(4), 12);
        RET(1, 5);
    }
    if (ARG(4))
        wr32(ARG(4), 0);
    RET(0, 5);
}

static void sh_GetClipboardData(Guest* g) { RET(0, 1); }
static void sh_GetMenu(Guest* g) { RET(0, 1); }
static void sh_CreateMenu(Guest* g) { RET(0x3E400001u, 0); }
static void sh_SetDlgItemTextW(Guest* g) { RET(1, 3); }
static void sh_ClipCursor(Guest* g) { RET(1, 1); }
static void sh_ToAscii(Guest* g) { RET(0, 5); }

/* --- windows: text, family, state, invalidation -------------------------------------------------------- */
static void sh_GetWindowTextLengthA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    RET(w ? strlen(w->title) : 0, 1);
}

/* GetWindowTextA(hwnd, buf, size) */
static void sh_GetWindowTextA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    int32_t n = (int32_t)ARG(2);
    if (!w || n <= 0)
        RET(0, 3);
    size_t k = strlen(w->title);
    if (k > (size_t)n - 1)
        k = (size_t)n - 1;
    memcpy(GUEST_PTR(ARG(1)), w->title, k);
    wr8(ARG(1) + (uint32_t)k, 0);
    RET(k, 3);
}

static void sh_SetWindowTextA(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    snprintf(w->title, sizeof w->title, "%s", ARG(1) ? ARGS(1) : "");
    if (w->sdl)
        SDL_SetWindowTitle(w->sdl, w->title);
    RET(1, 2);
}

static void sh_GetParent(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    RET(w && wnd(w->parent) ? w->parent : 0, 1);
}

static void sh_GetDlgCtrlID(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    RET(w ? w->id : 0, 1);
}

/* EnableWindow(hwnd, enable): whether it was disabled */
static void sh_EnableWindow(Guest* g)
{
    Wnd* w = wnd(ARG(0));
    if (!w)
        RET(0, 2);
    int was = w->disabled;
    w->disabled = !ARG(1);
    RET(was, 2);
}

/* EnumChildWindows(parent, proc(hwnd, lparam), lparam): every descendant, depth first */
static int enum_children(uint32_t parent, uint32_t proc, uint32_t lparam)
{
    for (int i = 0; i < MAX_WINDOWS; ++i)
        if (g_wnds[i].used && g_wnds[i].parent == parent && g_wnds[i].hwnd != parent)
        {
            uint32_t args[2] = { g_wnds[i].hwnd, lparam };
            uint32_t h = g_wnds[i].hwnd;
            if (!guest_call(proc, 2, args))
                return 0;
            if (!enum_children(h, proc, lparam))
                return 0;
        }
    return 1;
}

static void sh_EnumChildWindows(Guest* g)
{
    if (ARG(0))
        enum_children(ARG(0), ARG(1), ARG(2));
    RET(1, 3);
}

/* the screen position of a window's client origin (a child's is its parent's plus its own) */
static void screen_origin(uint32_t hwnd, int32_t* x, int32_t* y)
{
    *x = *y = 0;
    for (int depth = 0; depth < 8; ++depth)
    {
        Wnd* w = wnd(hwnd);
        if (!w)
            return;
        *x += w->x, *y += w->y;
        hwnd = w->parent;
    }
}

/* MapWindowPoints(from, to, points, n): the offset, as MAKELONG(dx, dy) */
static void sh_MapWindowPoints(Guest* g)
{
    int32_t fx, fy, tx, ty;
    screen_origin(ARG(0), &fx, &fy);
    screen_origin(ARG(1), &tx, &ty);
    int32_t dx = fx - tx, dy = fy - ty;
    for (uint32_t i = 0; i < ARG(3); ++i)
    {
        uint32_t p = ARG(2) + 8 * i;
        wr32(p, rd32(p) + (uint32_t)dx), wr32(p + 4, rd32(p + 4) + (uint32_t)dy);
    }
    RET(((uint32_t)(uint16_t)dy << 16) | (uint16_t)dx, 4);
}

/* the visible window under a screen point, the deepest child first */
static uint32_t window_at(int32_t x, int32_t y, uint32_t parent)
{
    for (int i = MAX_WINDOWS - 1; i >= 0; --i)
    {
        Wnd* w = &g_wnds[i];
        if (!w->used || !w->visible || w->parent != parent || w->hwnd == parent)
            continue;
        int32_t ox, oy;
        screen_origin(w->hwnd, &ox, &oy);
        if (x >= ox && y >= oy && x < ox + w->w && y < oy + w->h)
        {
            uint32_t c = window_at(x, y, w->hwnd);
            return c ? c : w->hwnd;
        }
    }
    return 0;
}

/* WindowFromPoint(POINT): the point by value */
static void sh_WindowFromPoint(Guest* g) { RET(window_at((int32_t)ARG(0), (int32_t)ARG(1), 0), 2); }

/* ChildWindowFromPoint(parent, POINT) / ChildWindowFromPointEx(parent, POINT, flags): the point in
 * the parent's client coordinates; the parent itself when no child is there, 0 when outside */
static uint32_t child_from_point(uint32_t parent, int32_t x, int32_t y)
{
    Wnd* p = wnd(parent);
    if (!p || x < 0 || y < 0 || x >= p->w || y >= p->h)
        return 0;
    for (int i = 0; i < MAX_WINDOWS; ++i)
    {
        Wnd* w = &g_wnds[i];
        if (w->used && w->parent == parent && w->hwnd != parent && x >= w->x && y >= w->y && x < w->x + w->w && y < w->y + w->h)
            return w->hwnd;
    }
    return parent;
}
static void sh_ChildWindowFromPoint(Guest* g) { RET(child_from_point(ARG(0), (int32_t)ARG(1), (int32_t)ARG(2)), 3); }
static void sh_ChildWindowFromPointEx(Guest* g) { RET(child_from_point(ARG(0), (int32_t)ARG(1), (int32_t)ARG(2)), 4); }

/* InvalidateRect(hwnd, rect, erase): one WM_PAINT until it is painted (NULL: every window) */
static void invalidate(Wnd* w)
{
    if (w->paint_pending)
        return;
    w->paint_pending = 1;
    post(w->tid, w->hwnd, 0x000F /* WM_PAINT */, 0, 0);
}

static void sh_InvalidateRect(Guest* g)
{
    if (!ARG(0))
    {
        for (int i = 0; i < MAX_WINDOWS; ++i)
            if (g_wnds[i].used)
                invalidate(&g_wnds[i]);
        RET(1, 3);
    }
    Wnd* w = wnd(ARG(0));
    if (w)
        invalidate(w);
    RET(w != NULL, 3);
}

void user32_validate(uint32_t hwnd)
{
    Wnd* w = wnd(hwnd);
    if (w)
        w->paint_pending = 0;
}

static void sh_ValidateRect(Guest* g)
{
    user32_validate(ARG(0));
    RET(1, 2);
}

/* WaitMessage: until this thread has a message (the game's frame pacer waits here for its ticker's) */
static void sh_WaitMessage(Guest* g)
{
    uint32_t tid = gt_self()->tid;
    Msg m;
    for (;;)
    {
        pump();
        if (take(tid, 0, 0, 0, 0, &m))
            break;
        gt_unlock();
        plat_sleep_ms(1);
        gt_lock();
    }
    RET(1, 0);
}

static void sh_MessageBeep(Guest* g) { RET(1, 1); }
static void sh_GetDialogBaseUnits(Guest* g) { RET(0x00100008u, 0); } /* 8 x 16 */
static void sh_CopyIcon(Guest* g) { RET(ARG(0), 1); }
static void sh_DestroyCursor(Guest* g) { RET(1, 1); }

/* CreateCursor(instance, x hot, y hot, w, h, and mask, xor mask): a handle the game hands back */
static void sh_CreateCursor(Guest* g)
{
    static uint32_t next = 0x00030100u;
    RET(next++, 7);
}

/* SetTimer / KillTimer: no WM_TIMER yet (rt_log says so once). */
static void sh_SetTimer(Guest* g)
{
    static int said;
    if (!said++)
        rt_log("[recomp] SetTimer(%u ms): WM_TIMER is not delivered yet\n", ARG(2));
    RET(ARG(1) ? ARG(1) : 1, 4);
}
static void sh_KillTimer(Guest* g) { RET(1, 2); }

/* DialogBoxIndirectParamA(hInstance, template, parent, proc, param): a dialog built from a template in
 * memory (CE r4 makes one at 0x51a695). There's no dialog manager here, so it isn't shown: it answers
 * -1, Windows' failure, and says where it came from, so the game goes on rather than stopping. */
static void sh_DialogBoxIndirectParamA(Guest* g)
{
    rt_log("[recomp] DialogBoxIndirectParamA from %08x: dialogs from templates aren't shown; answered -1\n",
           rd32(g->esp));
    RET(0xFFFFFFFFu, 5);
}

/* EndDialog(hDlg, result): no dialog of a template is ever up (above) */
static void sh_EndDialog(Guest* g) { RET(0, 2); }

static void sh_MessageBoxA(Guest* g)
{
    rt_log("[recomp] MessageBoxA \"%s\": %s\n", ARG(2) ? ARGS(2) : "", ARG(1) ? ARGS(1) : "");
    RET(1, 4); /* IDOK */
}

static void sh_MessageBoxW(Guest* g)
{
    uint32_t t = w_ascii(ARG(1)), c = w_ascii(ARG(2));
    rt_log("[recomp] MessageBoxW \"%s\": %s\n", c ? (const char*)GUEST_PTR(c) : "", t ? (const char*)GUEST_PTR(t) : "");
    if (t)
        gheap_free(t);
    if (c)
        gheap_free(c);
    RET(1, 4);
}

static const ShimDef USER32_XIV[] = {
    { "user32.dll", "RegisterClassExA", sh_RegisterClassExA },
    { "user32.dll", "RegisterClassExW", sh_RegisterClassExW },
    { "user32.dll", "CreateWindowExW", sh_CreateWindowExW },
    { "user32.dll", "DefWindowProcW", sh_DefWindowProcW },
    { "user32.dll", "PeekMessageW", sh_PeekMessageW },
    { "user32.dll", "DispatchMessageW", sh_DispatchMessageW },
    { "user32.dll", "SetWindowTextW", sh_SetWindowTextW },
    { "user32.dll", "SetWindowLongA", sh_SetWindowLongA },
    { "user32.dll", "GetWindowLongA", sh_GetWindowLongA },
    { "user32.dll", "SetWindowPos", sh_SetWindowPos },
    { "user32.dll", "SetCapture", sh_SetCapture },
    { "user32.dll", "ReleaseCapture", sh_ReleaseCapture },
    { "user32.dll", "GetActiveWindow", sh_GetActiveWindow },
    { "user32.dll", "SetActiveWindow", sh_SetActiveWindow },
    { "user32.dll", "GetDesktopWindow", sh_GetDesktopWindow },
    { "user32.dll", "EnumWindows", sh_EnumWindows },
    { "user32.dll", "GetProcessWindowStation", sh_GetProcessWindowStation },
    { "user32.dll", "GetUserObjectInformationW", sh_GetUserObjectInformationW },
    { "user32.dll", "GetClipboardData", sh_GetClipboardData },
    { "user32.dll", "GetMenu", sh_GetMenu },
    { "user32.dll", "CreateMenu", sh_CreateMenu },
    { "user32.dll", "SetDlgItemTextW", sh_SetDlgItemTextW },
    { "user32.dll", "ClipCursor", sh_ClipCursor },
    { "user32.dll", "ToAscii", sh_ToAscii },
    { "user32.dll", "SetTimer", sh_SetTimer },
    { "user32.dll", "GetWindowTextLengthA", sh_GetWindowTextLengthA },
    { "user32.dll", "GetWindowTextA", sh_GetWindowTextA },
    { "user32.dll", "SetWindowTextA", sh_SetWindowTextA },
    { "user32.dll", "GetParent", sh_GetParent },
    { "user32.dll", "GetDlgCtrlID", sh_GetDlgCtrlID },
    { "user32.dll", "EnableWindow", sh_EnableWindow },
    { "user32.dll", "EnumChildWindows", sh_EnumChildWindows },
    { "user32.dll", "MapWindowPoints", sh_MapWindowPoints },
    { "user32.dll", "WindowFromPoint", sh_WindowFromPoint },
    { "user32.dll", "ChildWindowFromPoint", sh_ChildWindowFromPoint },
    { "user32.dll", "ChildWindowFromPointEx", sh_ChildWindowFromPointEx },
    { "user32.dll", "InvalidateRect", sh_InvalidateRect },
    { "user32.dll", "ValidateRect", sh_ValidateRect },
    { "user32.dll", "WaitMessage", sh_WaitMessage },
    { "user32.dll", "MessageBeep", sh_MessageBeep },
    { "user32.dll", "GetDialogBaseUnits", sh_GetDialogBaseUnits },
    { "user32.dll", "CopyIcon", sh_CopyIcon },
    { "user32.dll", "DestroyCursor", sh_DestroyCursor },
    { "user32.dll", "CreateCursor", sh_CreateCursor },
    { "user32.dll", "KillTimer", sh_KillTimer },
    { "user32.dll", "MessageBoxA", sh_MessageBoxA },
    { "user32.dll", "DialogBoxIndirectParamA", sh_DialogBoxIndirectParamA },
    { "user32.dll", "EndDialog", sh_EndDialog },
    { "user32.dll", "MessageBoxW", sh_MessageBoxW },
    { NULL, NULL, NULL },
};

static const ShimDef USER32[] = {
    { "user32.dll", "RegisterClassA", sh_RegisterClassA },
    { "user32.dll", "UnregisterClassA", sh_UnregisterClassA },
    { "user32.dll", "AdjustWindowRectEx", sh_AdjustWindowRectEx },
    { "user32.dll", "AdjustWindowRect", sh_AdjustWindowRect },
    { "user32.dll", "CreateWindowExA", sh_CreateWindowExA },
    { "user32.dll", "DestroyWindow", sh_DestroyWindow },
    { "user32.dll", "DefWindowProcA", sh_DefWindowProcA },
    { "user32.dll", "ShowWindow", sh_ShowWindow },
    { "user32.dll", "UpdateWindow", sh_UpdateWindow },
    { "user32.dll", "GetWindowRect", sh_GetWindowRect },
    { "user32.dll", "GetClientRect", sh_GetClientRect },
    { "user32.dll", "SetRect", sh_SetRect },
    { "user32.dll", "ClientToScreen", sh_ClientToScreen },
    { "user32.dll", "ScreenToClient", sh_ScreenToClient },
    { "user32.dll", "GetCursorPos", sh_GetCursorPos },
    { "user32.dll", "GetSystemMetrics", sh_GetSystemMetrics },
    { "user32.dll", "GetSystemMenu", sh_GetSystemMenu },
    { "user32.dll", "InsertMenuItemA", sh_InsertMenuItemA },
    { "user32.dll", "LoadStringA", sh_LoadStringA },
    { "user32.dll", "LoadIconA", sh_LoadIconA },
    { "user32.dll", "LoadCursorA", sh_LoadCursorA },
    { "user32.dll", "LoadCursorFromFileA", sh_LoadCursorFromFileA },
    { "user32.dll", "SetCursor", sh_SetCursor },
    { "user32.dll", "ShowCursor", sh_ShowCursor },
    { "comctl32.dll", "#410", sh_SetWindowSubclass },
    { "comctl32.dll", "#411", sh_GetWindowSubclass },
    { "comctl32.dll", "#412", sh_RemoveWindowSubclass },
    { "comctl32.dll", "#413", sh_DefSubclassProc },
    { "user32.dll", "SetWindowsHookExA", sh_SetWindowsHookExA },
    { "user32.dll", "UnhookWindowsHookEx", sh_UnhookWindowsHookEx },
    { "user32.dll", "CallNextHookEx", sh_CallNextHookEx },
    { "user32.dll", "GetKeyboardState", sh_GetKeyboardState },
    { "user32.dll", "GetKeyState", sh_GetKeyState },
    { "user32.dll", "GetAsyncKeyState", sh_GetAsyncKeyState },
    { "user32.dll", "GetKeyboardLayout", sh_GetKeyboardLayout },
    { "user32.dll", "GetForegroundWindow", sh_GetForegroundWindow },
    { "user32.dll", "GetFocus", sh_GetFocus },
    { "user32.dll", "SetFocus", sh_SetFocus },
    { "user32.dll", "SetForegroundWindow", sh_SetForegroundWindow },
    { "user32.dll", "IsWindow", sh_IsWindow },
    { "user32.dll", "IsIconic", sh_IsIconic },
    { "user32.dll", "IsWindowVisible", sh_IsWindowVisible },
    { "user32.dll", "PeekMessageA", sh_PeekMessageA },
    { "user32.dll", "GetMessageA", sh_GetMessageA },
    { "user32.dll", "TranslateMessage", sh_TranslateMessage },
    { "user32.dll", "DispatchMessageA", sh_DispatchMessageA },
    { "user32.dll", "SendMessageA", sh_SendMessageA },
    { "user32.dll", "PostMessageA", sh_PostMessageA },
    { "user32.dll", "PostThreadMessageA", sh_PostThreadMessageA },
    { "user32.dll", "PostQuitMessage", sh_PostQuitMessage },
    { "user32.dll", "GetQueueStatus", sh_GetQueueStatus },
    { "user32.dll", "MsgWaitForMultipleObjects", sh_MsgWaitForMultipleObjects },
    { "winmm.dll", "timeGetTime", sh_timeGetTime },
    { "winmm.dll", "timeBeginPeriod", sh_timeBeginPeriod },
    { "winmm.dll", "timeEndPeriod", sh_timeEndPeriod },
    { "winmm.dll", "timeGetDevCaps", sh_timeGetDevCaps },
    { "winmm.dll", "timeSetEvent", sh_timeSetEvent },
    { "winmm.dll", "timeKillEvent", sh_timeKillEvent },
    { "user32.dll", "GetWindowThreadProcessId", sh_GetWindowThreadProcessId },
    { "user32.dll", "keybd_event", sh_keybd_event },
    { "user32.dll", "MapVirtualKeyA", sh_MapVirtualKeyA },
    { "user32.dll", "FindWindowA", sh_FindWindowA },
    { "user32.dll", "wsprintfA", sh_wsprintfA },
    { "user32.dll", "wvsprintfA", sh_wvsprintfA },
    { "user32.dll", "RegisterWindowMessageA", sh_RegisterWindowMessageA },
    { "user32.dll", "RemoveMenu", sh_RemoveMenu },
    { "user32.dll", "AttachThreadInput", sh_AttachThreadInput },
    { "user32.dll", "SetCursorPos", sh_SetCursorPos },
    { "user32.dll", "OpenClipboard", sh_OpenClipboard },
    { "user32.dll", "EmptyClipboard", sh_EmptyClipboard },
    { "user32.dll", "CloseClipboard", sh_CloseClipboard },
    { "user32.dll", "SetClipboardData", sh_SetClipboardData },
    { "user32.dll", "SystemParametersInfoA", sh_SystemParametersInfoA },
    { "user32.dll", "GetWindowPlacement", sh_GetWindowPlacement },
    { "user32.dll", "MoveWindow", sh_MoveWindow },
    { "imm32.dll", "ImmGetContext", sh_ImmGetContext },
    { "imm32.dll", "ImmReleaseContext", sh_ImmReleaseContext },
    { "imm32.dll", "ImmGetOpenStatus", sh_ImmGetOpenStatus },
    { "imm32.dll", "ImmSetOpenStatus", sh_ImmSetOpenStatus },
    { "imm32.dll", "ImmNotifyIME", sh_ImmNotifyIME },
    { "imm32.dll", "ImmSetCandidateWindow", sh_ImmSetCandidateWindow },
    { "imm32.dll", "ImmSetCompositionWindow", sh_ImmSetCompositionWindow },
    { "imm32.dll", "ImmGetCandidateListA", sh_ImmGetCandidateListA },
    { "imm32.dll", "ImmGetCandidateListCountA", sh_ImmGetCandidateListCountA },
    { "imm32.dll", "ImmGetCompositionStringA", sh_ImmGetCompositionStringA },
    { "imm32.dll", "ImmSetCompositionStringA", sh_ImmSetCompositionStringA },
    { "imm32.dll", "ImmGetConversionStatus", sh_ImmGetConversionStatus },
    { "imm32.dll", "ImmSetConversionStatus", sh_ImmSetConversionStatus },
    { "imm32.dll", "ImmGetDescriptionA", sh_ImmGetDescriptionA },
    { "imm32.dll", "ImmGetVirtualKey", sh_ImmGetVirtualKey },
    { NULL, NULL, NULL },
};

void user32_init(void)
{
    thunk_register(USER32);
    thunk_register(USER32_XIV);
}

void* user32_sdl_window(uint32_t hwnd)
{
    Wnd* w = wnd(hwnd);
    return w ? w->sdl : NULL;
}

void user32_set_ui_aspect(float aspect) { g_ui_aspect = aspect; }

float user32_ui_squeeze(uint32_t hwnd)
{
    Wnd* w = wnd(hwnd);
    return w ? ui_squeeze(w) : 1.0f;
}

void user32_shown_size(uint32_t hwnd, uint32_t* cw, uint32_t* ch)
{
    Wnd* w = wnd(hwnd);
    if (w)
    {
        int sw, sh;
        shown(w, &sw, &sh);
        *cw = (uint32_t)sw, *ch = (uint32_t)sh;
    }
}

void user32_client_size(uint32_t hwnd, uint32_t* cw, uint32_t* ch)
{
    Wnd* w = wnd(hwnd);
    if (w)
        *cw = (uint32_t)w->w, *ch = (uint32_t)w->h;
}

void user32_client_origin(uint32_t hwnd, int32_t* x, int32_t* y)
{
    Wnd* w = wnd(hwnd);
    if (w)
        *x = w->x, *y = w->y;
}

/* the real desktop, for sizing our windows */
/* the desktop in points (the window's units) */
static void host_desktop(uint32_t* w, uint32_t* h, uint32_t* hz)
{
    *w = 1920, *h = 1080, *hz = 60;
    sdl_up();
    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    if (dm)
    {
        *w = (uint32_t)dm->w, *h = (uint32_t)dm->h;
        if (dm->refresh_rate > 0)
            *hz = (uint32_t)(dm->refresh_rate + 0.5f);
    }
}


float user32_display_density(void)
{
    sdl_up();
    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    return dm && dm->pixel_density > 1.0f ? dm->pixel_density : 1.0f;
}

void user32_set_zoom(float z) { g_zoom = z; }

float user32_zoom(void) { return zoom(); }

/* The screen as the game sees it: the desktop, or EVN_SCREEN=<w>x<h> (the game picks its mode from
 * the screen's size, so a test run that clicks at fixed points sets it). */
void user32_desktop_mode(uint32_t* w, uint32_t* h, uint32_t* hz)
{
    host_desktop(w, h, hz);
    float k = user32_display_density() / zoom(); /* points to the game's pixels */
    if (k != 1.0f)
        *w = (uint32_t)lroundf((float)*w * k), *h = (uint32_t)lroundf((float)*h * k);
    const char* s = getenv("EVN_SCREEN");
    unsigned sw, sh;
    if (s && sscanf(s, "%ux%u", &sw, &sh) == 2 && sw >= 640 && sh >= 480)
        *w = sw, *h = sh;
    *w -= (uint32_t)g_reserved_w; /* the side panel's (user32_reserve_width) */
    g_cut = (int)(*w & 3u);      /* to a multiple of 4 (g_cut) */
    *w -= (uint32_t)g_cut;
}

/* the whole screen, the reserved width included (the shell's layout) */
void user32_screen_size(uint32_t* w, uint32_t* h)
{
    uint32_t hz;
    user32_desktop_mode(w, h, &hz);
    *w += (uint32_t)canvas_extra();
}
