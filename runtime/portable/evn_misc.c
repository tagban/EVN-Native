/* The small Windows functions EV Nova imports beyond what the shared runtime has: the rest of
 * KERNEL32 (with GetPrivateProfile*, which CE reads ddraw.ini through), ADVAPI32, SHELL32,
 * COMCTL32, comdlg32, cnc-ddraw's DDIsWindowed, and WSOCK32 - the network, always off.
 *
 * Wide-character (W) functions are reached only on CE's Wine path; they are given as the A
 * function on a converted string, through a scratch buffer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "evn.h"
#include "gthread.h"
#include "gwin.h"
#include "k32.h"
#include "kobj.h"
#include "plat.h"
#include "thunk.h"
#include "vfile.h"
#include "vfs.h"

#define EXE_HANDLE 0x00400000u
#define ERROR_FILE_NOT_FOUND 2u
#define ERROR_ACCESS_DENIED 5u
#define ERROR_INSUFFICIENT_BUFFER 122u

/* Copies a host string to a guest buffer of n bytes: the length copied (truncated, NUL-ended). */
static uint32_t put_str(uint32_t buf, uint32_t n, const char* s)
{
    if (!n)
        return 0;
    uint32_t len = (uint32_t)strlen(s);
    uint32_t copy = len < n ? len : n - 1;
    memcpy(GUEST_PTR(buf), s, copy);
    wr8(buf + copy, 0);
    return copy;
}

/* A guest UTF-16 string as code page 1252 (anything else '?'). */
static void narrow(uint32_t w, char* out, size_t n)
{
    size_t i = 0;
    for (; w && i + 1 < n; ++i)
    {
        uint16_t c = rd16(w + 2 * (uint32_t)i);
        if (!c)
            break;
        out[i] = (char)(c < 256 ? c : '?');
    }
    out[i] = 0;
}

/* A scratch guest buffer for one converted string at a time (shims run under the guest lock). */
static uint32_t scratch(void)
{
    static uint32_t s;
    if (!s)
        s = gheap_alloc(1024, 1);
    return s;
}

/* Calls the shim for dll!name in place of the running one: the A function for a W one. */
static void delegate(Guest* g, const char* dll, const char* name)
{
    Shim fn = thunk_find_shim(dll, name);
    if (!fn)
        rt_fatal(g, rd32(g->esp), name);
    fn(g);
}

/* --- KERNEL32 ---------------------------------------------------------------------------------- */
static void sh_SleepEx(Guest* g)
{
    delegate(g, "kernel32.dll", "Sleep"); /* pops the return address and the first argument */
    g->esp += 4;
    g->eax = 0;
}

static void sh_GetConsoleTitleA(Guest* g) { RET(0, 2); }
static void sh_SetConsoleTitleA(Guest* g) { RET(1, 1); }
static void sh_VirtualLock(Guest* g) { RET(1, 2); }
static void sh_VirtualUnlock(Guest* g) { RET(1, 2); }
static void sh_GlobalSize(Guest* g)
{
    uint32_t n = gheap_size(ARG(0));
    RET(n == ~0u ? 0 : n, 1);
}
static void sh_GlobalFree(Guest* g)
{
    if (ARG(0))
        gheap_free(ARG(0));
    RET(0, 1);
}
static void sh_SetErrorMode(Guest* g) { RET(0, 1); }
static void sh_IsDebuggerPresent(Guest* g) { RET(0, 0); }
static void sh_GetLogicalDrives(Guest* g) { RET(1u << 2, 0); } /* C: */
static void sh_GetHandleInformation(Guest* g)
{
    if (ARG(1))
        wr32(ARG(1), 0);
    RET(1, 2);
}

/* GetVolumeInformationA(root, name, name_size, &serial, &max_component, &flags, fs, fs_size) */
static void sh_GetVolumeInformationA(Guest* g)
{
    if (ARG(1))
        put_str(ARG(1), ARG(2), "EV NOVA");
    if (ARG(3))
        wr32(ARG(3), 0x4E4F5641u);
    if (ARG(4))
        wr32(ARG(4), 255);
    if (ARG(5))
        wr32(ARG(5), 0x3u); /* case-sensitive search, case-preserved names */
    if (ARG(6))
        put_str(ARG(6), ARG(7), "NTFS");
    RET(1, 8);
}

static uint32_t path_answer(uint32_t buf, uint32_t n, const char* s)
{
    uint32_t len = (uint32_t)strlen(s);
    if (len + 1 > n)
        return len + 1; /* the size needed */
    put_str(buf, n, s);
    return len;
}

static void sh_GetSystemDirectoryA(Guest* g) { RET(path_answer(ARG(0), ARG(1), "C:\\Windows\\System32"), 2); }
static void sh_GetWindowsDirectoryA(Guest* g) { RET(path_answer(ARG(0), ARG(1), "C:\\Windows"), 2); }
/* GetTempPathA(n, buf): the profile's Temp folder (made by the host at start-up) */
static void sh_GetTempPathA(Guest* g) { RET(path_answer(ARG(1), ARG(0), "C:\\users\\Player\\AppData\\Local\\Temp\\"), 2); }

/* SearchPathA(path, file, ext, n, buf, &file_part): the given folder, else the current one, else
 * the game's */
static void sh_SearchPathA(Guest* g)
{
    const char* file = ARGS(1);
    char name[600], full[1024], host[1400];
    snprintf(name, sizeof name, "%s%s", file, ARG(2) && !strchr(file, '.') ? ARGS(2) : "");
    const char* dirs[3] = { ARG(0) ? ARGS(0) : NULL, vfs_cwd(), "C:\\EV Nova" };
    for (int i = 0; i < 3; ++i)
    {
        if (!dirs[i])
            continue;
        char guest[1024];
        if (name[0] && name[1] == ':')
            snprintf(guest, sizeof guest, "%s", name);
        else
            snprintf(guest, sizeof guest, "%s\\%s", dirs[i], name);
        PlatStat st;
        if (!vfs_full_path(guest, full, sizeof full) || !vfs_host_path(full, host, sizeof host) || !vf_stat(host, &st))
            continue;
        uint32_t len = (uint32_t)strlen(full);
        if (len + 1 > ARG(3))
            RET(len + 1, 6);
        put_str(ARG(4), ARG(3), full);
        if (ARG(5))
        {
            const char* slash = strrchr(full, '\\');
            wr32(ARG(5), ARG(4) + (uint32_t)(slash ? slash + 1 - full : 0));
        }
        RET(len, 6);
    }
    gt_set_error(ERROR_FILE_NOT_FOUND);
    RET(0, 6);
}

static void sh_GetModuleHandleW(Guest* g)
{
    if (!ARG(0))
        RET(EXE_HANDLE, 1);
    char n[260];
    narrow(ARG(0), n, sizeof n);
    put_str(scratch(), 1024, n);
    wr32(g->esp + 4, scratch());
    delegate(g, "kernel32.dll", "GetModuleHandleA");
}

/* GetModuleFileNameW(module, buf, n): the A answer, widened */
static void sh_GetModuleFileNameW(Guest* g)
{
    uint32_t buf = ARG(1), n = ARG(2);
    wr32(g->esp + 8, scratch());
    wr32(g->esp + 12, 1024);
    delegate(g, "kernel32.dll", "GetModuleFileNameA");
    uint32_t len = g->eax;
    if (!n)
    {
        g->eax = 0;
        return;
    }
    uint32_t copy = len < n ? len : n - 1;
    for (uint32_t i = 0; i < copy; ++i)
        wr16(buf + 2 * i, rd8(scratch() + i));
    wr16(buf + 2 * copy, 0);
    g->eax = copy;
}

static void sh_GetProcessAffinityMask(Guest* g)
{
    if (ARG(1))
        wr32(ARG(1), 0xFu);
    if (ARG(2))
        wr32(ARG(2), 0xFu);
    RET(1, 3);
}
static void sh_SetProcessAffinityMask(Guest* g) { RET(1, 2); }

/* VirtualQuery(addr, &info, size): MEMORY_BASIC_INFORMATION for the page at addr */
static void sh_VirtualQuery(Guest* g)
{
    uint32_t a = ARG(0) & ~0xFFFu, out = ARG(1);
    if (ARG(2) < 28)
        RET(0, 3);
    int image = a >= rt_image_base && a < rt_image_base + rt_image_size;
    int committed = gwin_is_committed(a);
    uint32_t size = 0x1000;
    while (size < 0x10000000u && gwin_is_committed(a + size) == committed &&
           ((a + size >= rt_image_base && a + size < rt_image_base + rt_image_size) == image))
        size += 0x1000;
    wr32(out + 0, a);                                   /* BaseAddress */
    wr32(out + 4, image ? rt_image_base : a);           /* AllocationBase */
    wr32(out + 8, image ? 0x80u : 0x04u);               /* AllocationProtect */
    wr32(out + 12, size);                               /* RegionSize */
    wr32(out + 16, committed ? 0x1000u : 0x10000u);     /* State: MEM_COMMIT or MEM_FREE */
    wr32(out + 20, committed ? (image ? 0x40u : 0x04u) : 0x01u); /* Protect */
    wr32(out + 24, image ? 0x1000000u : 0x20000u);      /* Type: MEM_IMAGE or MEM_PRIVATE */
    RET(28, 3);
}

/* --- GetPrivateProfile*: INI files (CE's ddraw.ini) -------------------------------------------- */
#define MAX_OVERRIDE 8
static struct
{
    char section[64], key[64], value[64];
} g_ini_over[MAX_OVERRIDE];

void evn_ini_override(const char* section, const char* key, const char* value)
{
    int free_at = -1;
    for (int i = 0; i < MAX_OVERRIDE; ++i)
    {
        if (g_ini_over[i].key[0] && !strcasecmp(g_ini_over[i].section, section) && !strcasecmp(g_ini_over[i].key, key))
        {
            if (value)
                snprintf(g_ini_over[i].value, sizeof g_ini_over[i].value, "%s", value);
            else
                g_ini_over[i].key[0] = 0;
            return;
        }
        if (!g_ini_over[i].key[0] && free_at < 0)
            free_at = i;
    }
    if (value && free_at >= 0)
    {
        snprintf(g_ini_over[free_at].section, sizeof g_ini_over[free_at].section, "%s", section);
        snprintf(g_ini_over[free_at].key, sizeof g_ini_over[free_at].key, "%s", key);
        snprintf(g_ini_over[free_at].value, sizeof g_ini_over[free_at].value, "%s", value);
    }
}

static int ini_file_get(const char* file, const char* section, const char* key, char* out, size_t n);

/* The value of key in [section] of the INI at guest path file (or the runtime's own), into out; 0 if
 * absent. */
static int ini_get(const char* file, const char* section, const char* key, char* out, size_t n)
{
    for (int i = 0; i < MAX_OVERRIDE; ++i)
        if (g_ini_over[i].key[0] && !strcasecmp(g_ini_over[i].section, section) && !strcasecmp(g_ini_over[i].key, key))
        {
            snprintf(out, n, "%s", g_ini_over[i].value);
            return 1;
        }
    return ini_file_get(file, section, key, out, n);
}

int evn_ini_get(const char* file, const char* section, const char* key, char* out, size_t n)
{
    return ini_get(file, section, key, out, n);
}

static int ini_file_get(const char* file, const char* section, const char* key, char* out, size_t n)
{
    char guest[1024], host[1400];
    if (!strchr(file, '\\') && !strchr(file, '/'))
        snprintf(guest, sizeof guest, "C:\\Windows\\%s", file);
    else
        snprintf(guest, sizeof guest, "%s", file);
    char full[1024];
    if (!vfs_full_path(guest, full, sizeof full) || !vfs_host_path(full, host, sizeof host))
        return 0;
    size_t size = 0;
    unsigned char* data = vf_load(host, &size);
    if (!data)
        return 0;
    char* text = (char*)realloc(data, size + 1);
    text[size] = 0;
    int in_section = 0, found = 0;
    for (char* line = strtok(text, "\r\n"); line && !found; line = strtok(NULL, "\r\n"))
    {
        while (*line == ' ' || *line == '\t')
            line++;
        if (*line == ';' || *line == '#' || !*line)
            continue;
        if (*line == '[')
        {
            char* end = strchr(line, ']');
            if (end)
                *end = 0;
            in_section = !strcasecmp(line + 1, section);
            continue;
        }
        char* eq = strchr(line, '=');
        if (!in_section || !eq)
            continue;
        char* k_end = eq;
        while (k_end > line && (k_end[-1] == ' ' || k_end[-1] == '\t'))
            k_end--;
        *k_end = 0;
        if (strcasecmp(line, key))
            continue;
        char* v = eq + 1;
        while (*v == ' ' || *v == '\t')
            v++;
        size_t vl = strlen(v);
        while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t'))
            v[--vl] = 0;
        if (vl >= 2 && ((v[0] == '"' && v[vl - 1] == '"') || (v[0] == '\'' && v[vl - 1] == '\'')))
            v[vl - 1] = 0, v++;
        snprintf(out, n, "%s", v);
        found = 1;
    }
    free(text);
    return found;
}

/* GetPrivateProfileIntA(section, key, default, file) */
static void sh_GetPrivateProfileIntA(Guest* g)
{
    char v[64];
    if (!ARG(0) || !ARG(1) || !ARG(3) || !ini_get(ARGS(3), ARGS(0), ARGS(1), v, sizeof v))
        RET(ARG(2), 4);
    RET((uint32_t)(int32_t)strtol(v, NULL, 10), 4);
}

/* GetPrivateProfileStringA(section, key, default, buf, n, file); listing sections or keys (a NULL
 * section or key) is not supported and answers empty */
static void sh_GetPrivateProfileStringA(Guest* g)
{
    uint32_t buf = ARG(3), n = ARG(4);
    char v[1024];
    if (!n)
        RET(0, 6);
    if (!ARG(0) || !ARG(1))
    {
        wr8(buf, 0);
        if (n > 1)
            wr8(buf + 1, 0);
        RET(0, 6);
    }
    if (!ARG(5) || !ini_get(ARGS(5), ARGS(0), ARGS(1), v, sizeof v))
        snprintf(v, sizeof v, "%s", ARG(2) ? ARGS(2) : "");
    RET(put_str(buf, n, v), 6);
}

/* --- ADVAPI32 ---------------------------------------------------------------------------------- */
static void sh_GetUserNameA(Guest* g)
{
    const char* name = "Player";
    uint32_t need = (uint32_t)strlen(name) + 1;
    if (rd32(ARG(1)) < need)
    {
        wr32(ARG(1), need);
        gt_set_error(ERROR_INSUFFICIENT_BUFFER);
        RET(0, 2);
    }
    put_str(ARG(0), need, name);
    wr32(ARG(1), need);
    RET(1, 2);
}
static void sh_RegFlushKey(Guest* g) { RET(0, 1); }
/* the W registry functions: CE's Wine DLL-override setup only, never reached on our host */
static void sh_RegCreateKeyExW(Guest* g) { RET(ERROR_ACCESS_DENIED, 9); }
static void sh_RegQueryValueExW(Guest* g) { RET(ERROR_FILE_NOT_FOUND, 6); }
static void sh_RegSetValueExW(Guest* g) { RET(ERROR_ACCESS_DENIED, 6); }

/* --- SHELL32, COMCTL32, comdlg32, cnc-ddraw ------------------------------------------------------ */
/* ShellExecuteA(hwnd, verb, file, params, dir, show): logged, not run; > 32 is success */
static void sh_ShellExecuteA(Guest* g)
{
    rt_log("[evn] ShellExecuteA(%s, %s): not opened\n", ARG(1) ? ARGS(1) : "-", ARG(2) ? ARGS(2) : "-");
    RET(33, 6);
}
static void sh_SHChangeNotify(Guest* g) { RET(0, 4); }

/* SHGetFolderPathA(hwnd, csidl, token, flags, path): the profile's folders (boot.c makes them) */
static void sh_SHGetFolderPathA(Guest* g)
{
    const char* p = NULL;
    switch (ARG(1) & 0xFFu)
    {
    case 0x05: p = "C:\\users\\Player\\Documents"; break;          /* CSIDL_PERSONAL */
    case 0x1a: p = "C:\\users\\Player\\AppData\\Roaming"; break; /* CSIDL_APPDATA */
    case 0x1c: p = "C:\\users\\Player\\AppData\\Local"; break;   /* CSIDL_LOCAL_APPDATA */
    case 0x23: p = "C:\\users\\Player\\AppData\\Roaming"; break; /* CSIDL_COMMON_APPDATA: the player's own */
    case 0x10: p = "C:\\users\\Player\\Desktop"; break;            /* CSIDL_DESKTOPDIRECTORY */
    case 0x24: p = "C:\\Windows"; break;                             /* CSIDL_WINDOWS */
    case 0x25: p = "C:\\Windows\\System32"; break;                   /* CSIDL_SYSTEM */
    case 0x26: p = "C:\\Program Files"; break;                       /* CSIDL_PROGRAM_FILES */
    }
    rt_log("[evn] SHGetFolderPathA(%#x) -> %s\n", ARG(1), p ? p : "(none)");
    if (!p)
        RET(0x80070057u, 5); /* E_INVALIDARG */
    put_str(ARG(4), 260, p);
    RET(0, 5);
}
static void sh_InitCommonControls(Guest* g) { RET(0, 0); }
/* GetOpenFileNameA(ofn): the file picker is not there yet: as if cancelled */
static void sh_GetOpenFileNameA(Guest* g)
{
    rt_log("[evn] GetOpenFileNameA: no file picker yet (cancelled)\n");
    RET(0, 1);
}
static void sh_CommDlgExtendedError(Guest* g) { RET(0, 0); }
/* cnc-ddraw's export: whether its output is windowed (it is: our window, scaled) */
static void sh_DDIsWindowed(Guest* g) { RET(1, 0); }

/* --- WSOCK32, by ordinal: no network ------------------------------------------------------------ */
#define WSASYSNOTREADY 10091u
#define WSAENETDOWN 10050u
#define SOCKET_ERROR 0xFFFFFFFFu
static uint32_t g_wsa_error = WSAENETDOWN;
static void sh_WSAStartup(Guest* g) { RET(WSASYSNOTREADY, 2); }
static void sh_WSACleanup(Guest* g) { RET(0, 0); }
static void sh_WSAGetLastError(Guest* g) { RET(g_wsa_error, 0); }
#define WS_FAIL(fn, nargs) \
    static void fn(Guest* g) { RET(SOCKET_ERROR, nargs); }
WS_FAIL(sh_ws_accept, 3)
WS_FAIL(sh_ws_bind, 3)
WS_FAIL(sh_ws_closesocket, 1)
WS_FAIL(sh_ws_connect, 3)
WS_FAIL(sh_ws_getsockname, 3)
WS_FAIL(sh_ws_getsockopt, 5)
WS_FAIL(sh_ws_recv, 4)
WS_FAIL(sh_ws_recvfrom, 6)
WS_FAIL(sh_ws_send, 4)
WS_FAIL(sh_ws_sendto, 6)
WS_FAIL(sh_ws_setsockopt, 5)
WS_FAIL(sh_ws_shutdown, 2)
WS_FAIL(sh_ws_socket, 3) /* INVALID_SOCKET is ~0 too */
WS_FAIL(sh_ws_gethostname, 2)
static void sh_ws_gethostbyname(Guest* g) { RET(0, 1); }
static void sh_ws_gethostbyaddr(Guest* g) { RET(0, 3); }

static const ShimDef EVN_MISC[] = {
    { "kernel32.dll", "SleepEx", sh_SleepEx },
    { "kernel32.dll", "GetConsoleTitleA", sh_GetConsoleTitleA },
    { "kernel32.dll", "SetConsoleTitleA", sh_SetConsoleTitleA },
    { "kernel32.dll", "VirtualLock", sh_VirtualLock },
    { "kernel32.dll", "VirtualUnlock", sh_VirtualUnlock },
    { "kernel32.dll", "GlobalSize", sh_GlobalSize },
    { "kernel32.dll", "GlobalFree", sh_GlobalFree },
    { "kernel32.dll", "SetErrorMode", sh_SetErrorMode },
    { "kernel32.dll", "IsDebuggerPresent", sh_IsDebuggerPresent },
    { "kernel32.dll", "GetLogicalDrives", sh_GetLogicalDrives },
    { "kernel32.dll", "GetHandleInformation", sh_GetHandleInformation },
    { "kernel32.dll", "GetVolumeInformationA", sh_GetVolumeInformationA },
    { "kernel32.dll", "GetSystemDirectoryA", sh_GetSystemDirectoryA },
    { "kernel32.dll", "GetWindowsDirectoryA", sh_GetWindowsDirectoryA },
    { "kernel32.dll", "GetTempPathA", sh_GetTempPathA },
    { "kernel32.dll", "SearchPathA", sh_SearchPathA },
    { "kernel32.dll", "GetModuleHandleW", sh_GetModuleHandleW },
    { "kernel32.dll", "GetModuleFileNameW", sh_GetModuleFileNameW },
    { "kernel32.dll", "GetProcessAffinityMask", sh_GetProcessAffinityMask },
    { "kernel32.dll", "SetProcessAffinityMask", sh_SetProcessAffinityMask },
    { "kernel32.dll", "VirtualQuery", sh_VirtualQuery },
    { "kernel32.dll", "GetPrivateProfileIntA", sh_GetPrivateProfileIntA },
    { "kernel32.dll", "GetPrivateProfileStringA", sh_GetPrivateProfileStringA },
    { "advapi32.dll", "GetUserNameA", sh_GetUserNameA },
    { "advapi32.dll", "RegFlushKey", sh_RegFlushKey },
    { "advapi32.dll", "RegCreateKeyExW", sh_RegCreateKeyExW },
    { "advapi32.dll", "RegQueryValueExW", sh_RegQueryValueExW },
    { "advapi32.dll", "RegSetValueExW", sh_RegSetValueExW },
    { "shell32.dll", "ShellExecuteA", sh_ShellExecuteA },
    { "shell32.dll", "SHChangeNotify", sh_SHChangeNotify },
    { "shell32.dll", "SHGetFolderPathA", sh_SHGetFolderPathA },
    { "comctl32.dll", "#17", sh_InitCommonControls },
    { "comctl32.dll", "InitCommonControls", sh_InitCommonControls },
    { "comdlg32.dll", "GetOpenFileNameA", sh_GetOpenFileNameA },
    { "comdlg32.dll", "CommDlgExtendedError", sh_CommDlgExtendedError },
    { "ddraw.dll", "DDIsWindowed", sh_DDIsWindowed },
    { "wsock32.dll", "#115", sh_WSAStartup },
    { "wsock32.dll", "#116", sh_WSACleanup },
    { "wsock32.dll", "#111", sh_WSAGetLastError },
    { "wsock32.dll", "#1", sh_ws_accept },
    { "wsock32.dll", "#2", sh_ws_bind },
    { "wsock32.dll", "#3", sh_ws_closesocket },
    { "wsock32.dll", "#4", sh_ws_connect },
    { "wsock32.dll", "#6", sh_ws_getsockname },
    { "wsock32.dll", "#7", sh_ws_getsockopt },
    { "wsock32.dll", "#16", sh_ws_recv },
    { "wsock32.dll", "#17", sh_ws_recvfrom },
    { "wsock32.dll", "#19", sh_ws_send },
    { "wsock32.dll", "#20", sh_ws_sendto },
    { "wsock32.dll", "#21", sh_ws_setsockopt },
    { "wsock32.dll", "#22", sh_ws_shutdown },
    { "wsock32.dll", "#23", sh_ws_socket },
    { "wsock32.dll", "#51", sh_ws_gethostbyaddr },
    { "wsock32.dll", "#52", sh_ws_gethostbyname },
    { "wsock32.dll", "#57", sh_ws_gethostname },
    { NULL, NULL, NULL },
};

void evn_misc_init(void) { thunk_register(EVN_MISC); }
