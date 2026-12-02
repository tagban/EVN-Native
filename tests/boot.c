/* Boot test: the translated EV Nova.exe (Community Edition) on the portable runtime, no x86 anywhere.
 *
 * Maps EV Nova.exe into the 4 GB guest window with our loader (every import a thunk to a shim),
 * mounts the game folder at a Windows path, runs the image's TLS callbacks, then its entry point
 * (CE's start-up, which calls the original CRT start-up). Every Windows call the game makes goes
 * through the thunks; the first one with no shim stops the run and names itself, which is the
 * to-do list for the stand-ins.
 *
 * usage: boot <EV Nova folder>
 *   The folder is used as it is, and the game writes to it (prefs, pilots): run it on a copy.
 *
 * EVN_TRACE=1      every Windows call, as it is made (thunk.c)
 * EVN_FILELOG=1    every file the game opens (k32_io.c)
 * EVN_NOAUDIO=1    sound effects in silence (wave.c)
 * EVN_SHOT=<dir>   frames as PNG files, every EVN_SHOT_EVERY-th (present.c)
 * EVN_MAC_FONTS=1  CE's Geneva.ttf and Charcoal.ttf instead of the built-in fonts (fonts.c)
 * EVN_MODULE=<p>   built with XI_SPLIT (the launcher's host, ev-host): the game module to load
 *                  (runtime/xi_game.h), else ev_game.dylib beside the program
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "gthread.h"
#include "gwin.h"
#include "k32.h"
#include "pe.h"
#include "plat.h"
#include "thunk.h"
#include "shell.h"
#include "user32.h"
#include "vfs.h"
#include "evn.h"
#include "gdi.h"
#ifdef XI_SPLIT
#include "xi_game.h"
#endif

#define GAME_DIR "C:\\EV Nova"
#define EXE_NAME "EV Nova.exe"

/* A thread the game had suspended or ended, faulting before it got to stop: it just ends there
 * (kobj.c); 0 when that isn't the case. */
int k_thread_fault(void);

#ifndef _WIN32
/* SIGUSR2: this thread's native stack (translated functions are f_<guest address>) */
static void on_stack_request(int sig)
{
    (void)sig;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    void* frames[64];
    int k = backtrace(frames, 64);
    char head[64];
    int n = snprintf(head, sizeof head, "[boot] stack of thread %u:\n", plat_thread_id());
    write(2, head, (size_t)n);
    backtrace_symbols_fd(frames, k, 2);
    pthread_mutex_unlock(&m);
}

/* A host crash (SIGBUS/SIGSEGV/SIGILL/SIGTRAP): where, the guest registers as last stored, and
 * the native stack, before dying. */
static void on_crash(int sig, siginfo_t* si, void* ctx)
{
    (void)ctx;
    /* a thread the game had suspended or ended, faulting before it got to stop: it just ends */
    if ((sig == SIGBUS || sig == SIGSEGV) && k_thread_fault())
        return;
    char line[200];
    int n = snprintf(line, sizeof line, "\n[boot] signal %d at address %p (guest %08lx)\n", sig, si->si_addr,
        (unsigned long)((unsigned char*)si->si_addr - rt_guest_base));
    write(2, line, (size_t)n);
    GThread* t = gt_holds() ? gt_self() : NULL;
    if (t)
    {
        const Guest* g = &t->g;
        n = snprintf(line, sizeof line, "  last stored: eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x\n",
            g->eax, g->ecx, g->edx, g->ebx, g->esp, g->ebp, g->esi, g->edi);
        write(2, line, (size_t)n);
    }
    void* frames[40];
    int k = backtrace(frames, 40);
    backtrace_symbols_fd(frames, k, 2);
    _exit(128 + sig);
}

static void catch_crashes(void)
{
    /* its own stack, so a native stack overflow (runaway recursion in the game) still reports */
    stack_t alt = { .ss_sp = malloc(1 << 16), .ss_size = 1 << 16, .ss_flags = 0 };
    sigaltstack(&alt, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGTRAP, &sa, NULL);
    signal(SIGUSR2, on_stack_request);
}
#else
/* Windows: the same two cases. A fault in a thread told to stop ends that thread (a vectored
 * handler, which runs first); anything else is reported as the POSIX handler does, then the
 * process dies as Windows would have it. */
static LONG WINAPI on_fault(EXCEPTION_POINTERS* e)
{
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && k_thread_fault())
        return EXCEPTION_CONTINUE_EXECUTION; /* not reached: k_thread_fault ends the thread */
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS* e)
{
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    unsigned char* at = r->NumberParameters >= 2 ? (unsigned char*)r->ExceptionInformation[1] : NULL;
    fprintf(stderr, "\n[boot] exception %08lx at %p, address %p (guest %08lx)\n", (unsigned long)r->ExceptionCode,
        r->ExceptionAddress, (void*)at, (unsigned long)(at - rt_guest_base));
    GThread* t = gt_holds() ? gt_self() : NULL;
    if (t)
    {
        const Guest* g = &t->g;
        fprintf(stderr, "  last stored: eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x\n",
            g->eax, g->ecx, g->edx, g->ebx, g->esp, g->ebp, g->esi, g->edi);
    }
    void* frames[40];
    USHORT k = CaptureStackBackTrace(0, 40, frames, NULL);
    for (USHORT i = 0; i < k; ++i)
        fprintf(stderr, "  %2u %p\n", i, frames[i]);
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void catch_crashes(void)
{
    AddVectoredExceptionHandler(1, on_fault);
    SetUnhandledExceptionFilter(on_crash);
}

/* Windows has no exec, and a restart (the player's new plug-ins: shell.c's ed_restart) needs a new
 * process. So the host the launcher starts runs the game in a process of its own (EVN_GAME_CHILD
 * set), with the same command line, output and folder, and starts it again when it ends with
 * SHELL_RESTART_EXIT; otherwise it ends as the game did. The launcher's child lives as long as the
 * game, and a job object ends the game when the host ends. A scripted run moves on to its next
 * script here, as ed_restart does before exec on POSIX (EVN_INPUT_RESTART "a;b": a, then b). True
 * when the game ran (*code: how it ended); false in the game's own process, or when the game's
 * process can't be made (then the game runs in this one). */
static int watch_game(DWORD* code)
{
    if (GetEnvironmentVariableA("EVN_GAME_CHILD", NULL, 0))
        return 0;
    SetEnvironmentVariableA("EVN_GAME_CHILD", "1");
    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof li);
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    HANDLE std[3] = { si.hStdInput, si.hStdOutput, si.hStdError };
    for (int i = 0; i < 3; ++i)
        if (std[i] && std[i] != INVALID_HANDLE_VALUE)
            SetHandleInformation(std[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    /* started without a console (the launcher's way): the game's process makes none either */
    DWORD flags = CREATE_SUSPENDED | (GetConsoleWindow() ? 0 : CREATE_NO_WINDOW);
    for (int runs = 0;; ++runs)
    {
        wchar_t* cmd = _wcsdup(GetCommandLineW());
        PROCESS_INFORMATION pi;
        BOOL ok = cmd && CreateProcessW(NULL, cmd, NULL, NULL, TRUE, flags, NULL, NULL, &si, &pi);
        free(cmd);
        if (!ok)
        {
            fprintf(stderr, "[boot] cannot start the game's process (error %lu)%s\n", (unsigned long)GetLastError(),
                runs ? "" : ": the game runs in this one, without restarts");
            if (runs)
                return *code = 1, 1;
            SetEnvironmentVariableA("EVN_GAME_CHILD", NULL);
            return 0;
        }
        if (job)
            AssignProcessToJobObject(job, pi.hProcess);
        ResumeThread(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        *code = 1;
        GetExitCodeProcess(pi.hProcess, code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (*code != SHELL_RESTART_EXIT)
            return 1;
        char next[2048] = "";
        GetEnvironmentVariableA("EVN_INPUT_RESTART", next, sizeof next);
        char* rest = strchr(next, ';');
        if (rest)
            *rest++ = 0;
        SetEnvironmentVariableA("EVN_INPUT", next[0] ? next : NULL);
        SetEnvironmentVariableA("EVN_INPUT_RESTART", rest && *rest ? rest : NULL);
    }
}
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    DWORD ended;
    if (argc >= 2 && watch_game(&ended))
        ExitProcess(ended);
#endif
    catch_crashes();
#ifdef _WIN32
    /* Windows' C library has no line buffering (_IOLBF buffers fully): unbuffered, so the log is
     * whole however the game stops */
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0); /* rt_log's: buffered too when it's a file */
#else
    setvbuf(stdout, NULL, _IOLBF, 0);
#endif
    if (argc < 2)
    {
        printf("usage: boot <EV Nova folder>\n");
        return 2;
    }
    char exe[1024];
    snprintf(exe, sizeof exe, "%s%c" EXE_NAME, argv[1], plat_path_sep);

#ifdef XI_SPLIT
    /* the host without the game: the game module the launcher made (EVN_MODULE), else one beside
     * the program */
    char mod[1024], err[1200];
    if (getenv("EVN_MODULE") && *getenv("EVN_MODULE"))
        snprintf(mod, sizeof mod, "%s", getenv("EVN_MODULE"));
    else
    {
        snprintf(mod, sizeof mod, "%s", argv[0]);
        char* slash = strrchr(mod, '/');
#ifdef _WIN32
        if (strrchr(mod, '\\') > slash)
            slash = strrchr(mod, '\\');
#endif
        snprintf(slash ? slash + 1 : mod, sizeof mod - (size_t)(slash ? slash + 1 - mod : 0), "ev_game.%s",
#if defined(__APPLE__)
            "dylib"
#elif defined(_WIN32)
            "dll"
#else
            "so"
#endif
        );
    }
    if (!xi_game_load(mod, err, sizeof err))
    {
        printf("cannot load the game: %s\n", err);
        return 1;
    }
    printf("game module %s (build %s)\n", mod, xi_game->build);
#endif
    if (!gwin_init())
    {
        printf("cannot reserve the guest window\n");
        return 1;
    }
#ifdef XI_SPLIT
    xi_game_bind();
#endif
    printf("guest window at %p\n", (void*)rt_guest_base);
    gt_init();
    vfs_mount(GAME_DIR, argv[1]);
    /* EVN_USER: the host folder behind the guest's C: drive (default ./evn-user), laid out as Wine
     * does: drive_c\Windows (the game's prefs file lives there), drive_c\users\Player. The game
     * folder is mounted over C:\EV Nova. */
    const char* user = getenv("EVN_USER") ? getenv("EVN_USER") : "evn-user";
    char d[1024];
    static const char* const subs[] = { "", "/drive_c", "/drive_c/Windows", "/drive_c/Windows/System32", "/drive_c/users",
                                        "/drive_c/users/Player", "/drive_c/users/Player/Documents",
                                        "/drive_c/users/Player/AppData", "/drive_c/users/Player/AppData/Roaming",
                                        "/drive_c/users/Player/AppData/Local", "/drive_c/users/Player/AppData/Local/Temp",
                                        "/drive_c/users/Player/Desktop" };
    for (unsigned i = 0; i < sizeof subs / sizeof subs[0]; ++i)
    {
        snprintf(d, sizeof d, "%s%s", user, subs[i]);
        plat_mkdir(d);
    }
    snprintf(d, sizeof d, "%s/drive_c/", user); /* the trailing slash: "C:\\" maps onto it as a folder */
    vfs_mount("C:\\", d);
    k32_init(GAME_DIR, GAME_DIR "\\" EXE_NAME);
    k32_io_init();
    k32_misc_init();
    user32_init();
    shell_init(GAME_DIR, argc, argv);
    msvcrt_init();
    evn_misc_init();
    quicktime_init();
    gdi_init(GAME_DIR);
    ddraw_init();
    wave_init();
    dsound_init();
    gdiplus_init();
    vfs_init(GAME_DIR);
    reg_init(NULL, 0, NULL);
    rt_set_native_handler(thunk_dispatch);
    if (!pe_load(exe))
        return 1;
    msvcrt_bind(GAME_DIR "\\" EXE_NAME);
    unsigned missing = thunk_report_missing();
    printf("imports with no shim yet: %u (the run stops at the first one called)\n", missing);

    pe_tls_callbacks(1); /* DLL_PROCESS_ATTACH */
    /* The entry point takes no arguments and ends the process through ExitProcess. */
    uint32_t r = guest_call(rt_image_oep, 0, NULL);
    printf("the entry point returned %u\n", r);
    return 0;
}
