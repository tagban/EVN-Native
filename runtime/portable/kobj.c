/* Win32 kernel objects for the guest. See kobj.h. */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gthread.h"
#include "kobj.h"
#include "plat.h"

#define MAX_HANDLES 8192u
#define HANDLE_BASE 0x100u

struct KObject
{
    KKind kind;
    uint32_t refs;
    void* data;
    void (*close)(void* data);
    /* waitable state */
    int signaled, manual;
    int32_t count, max;
    uint32_t owner, recursion;
};

static KObject* g_slots[MAX_HANDLES];
static volatile uint32_t g_lock;         /* guards g_slots and every object's state */
static volatile uint32_t g_epoch;        /* advanced by every signal; waiters sleep on it */

static void lock(void)
{
    while (plat_atomic_cas32(&g_lock, 0, 1) != 0)
        plat_yield();
}

static void unlock(void)
{
    plat_atomic_cas32(&g_lock, 1, 0);
}

void k_poke(void)
{
    plat_atomic_add32(&g_epoch, 1);
    plat_wake_all32(&g_epoch);
}

static KObject* get(uint32_t h)
{
    if (h < HANDLE_BASE || (h & 3))
        return NULL;
    uint32_t i = (h - HANDLE_BASE) / 4;
    return i < MAX_HANDLES ? g_slots[i] : NULL;
}

static uint32_t insert(KObject* o)
{
    lock();
    for (uint32_t i = 0; i < MAX_HANDLES; ++i)
        if (!g_slots[i])
        {
            g_slots[i] = o;
            o->refs++;
            unlock();
            return HANDLE_BASE + 4 * i;
        }
    unlock();
    return 0;
}

uint32_t k_new(KKind kind, void* data, void (*close)(void* data))
{
    KObject* o = (KObject*)calloc(1, sizeof *o);
    o->kind = kind;
    o->data = data;
    o->close = close;
    uint32_t h = insert(o);
    if (!h)
        free(o);
    return h;
}

void* k_data(uint32_t h, KKind kind)
{
    lock();
    KObject* o = get(h);
    void* d = o && o->kind == kind ? o->data : NULL;
    unlock();
    return d;
}

static void release(KObject* o)
{
    /* called with the lock held */
    if (--o->refs)
        return;
    if (o->close)
        o->close(o->data);
    free(o);
}

int k_close(uint32_t h)
{
    lock();
    KObject* o = get(h);
    if (!o)
    {
        unlock();
        return 0;
    }
    g_slots[(h - HANDLE_BASE) / 4] = NULL;
    release(o);
    unlock();
    return 1;
}

uint32_t k_duplicate(uint32_t h)
{
    lock();
    KObject* o = get(h);
    if (!o)
    {
        unlock();
        return 0;
    }
    o->refs++; /* insert takes another */
    unlock();
    uint32_t d = insert(o);
    lock();
    o->refs--;
    unlock();
    return d;
}

/* --- waitables --------------------------------------------------------------------------------- */

uint32_t k_event(int manual, int initial)
{
    uint32_t h = k_new(K_EVENT, NULL, NULL);
    lock();
    KObject* o = get(h);
    o->manual = manual;
    o->signaled = initial;
    unlock();
    return h;
}

int k_event_set(uint32_t h, int state)
{
    lock();
    KObject* o = get(h);
    if (!o || o->kind != K_EVENT)
    {
        unlock();
        return 0;
    }
    o->signaled = state;
    unlock();
    if (state)
        k_poke();
    return 1;
}

uint32_t k_mutex(int owned)
{
    uint32_t h = k_new(K_MUTEX, NULL, NULL);
    lock();
    KObject* o = get(h);
    if (owned)
    {
        o->owner = plat_thread_id();
        o->recursion = 1;
    }
    unlock();
    return h;
}

int k_mutex_release(uint32_t h)
{
    lock();
    KObject* o = get(h);
    if (!o || o->kind != K_MUTEX || o->owner != plat_thread_id())
    {
        unlock();
        return 0;
    }
    if (--o->recursion == 0)
        o->owner = 0;
    int freed = !o->owner;
    unlock();
    if (freed)
        k_poke();
    return 1;
}

uint32_t k_semaphore(int32_t initial, int32_t max)
{
    uint32_t h = k_new(K_SEMAPHORE, NULL, NULL);
    lock();
    KObject* o = get(h);
    o->count = initial;
    o->max = max;
    unlock();
    return h;
}

int k_semaphore_release(uint32_t h, int32_t n, int32_t* previous)
{
    lock();
    KObject* o = get(h);
    if (!o || o->kind != K_SEMAPHORE || n <= 0 || o->count + n > o->max)
    {
        unlock();
        return 0;
    }
    if (previous)
        *previous = o->count;
    o->count += n;
    unlock();
    k_poke();
    return 1;
}

/* with the lock held */
static int ready(KObject* o, uint32_t tid)
{
    switch (o->kind)
    {
    case K_EVENT:
    case K_THREAD: return o->signaled;
    case K_MUTEX: return !o->owner || o->owner == tid;
    case K_SEMAPHORE: return o->count > 0;
    default: return 0;
    }
}

static void take(KObject* o, uint32_t tid)
{
    switch (o->kind)
    {
    case K_EVENT:
        if (!o->manual)
            o->signaled = 0;
        break;
    case K_MUTEX:
        o->owner = tid;
        o->recursion++;
        break;
    case K_SEMAPHORE: o->count--; break;
    default: break;
    }
}

static int self_doomed(void);

uint32_t k_wait(const uint32_t* handles, uint32_t n, int all, uint32_t ms)
{
    uint32_t tid = plat_thread_id();
    uint64_t deadline = ms == ~0u ? ~0ull : rt_monotonic_ns() + (uint64_t)ms * 1000000u;
    for (;;)
    {
        if (self_doomed()) /* TerminateThread: out of the wait, to end at the call's return */
            return K_WAIT_FAILED;
        lock();
        KObject* objs[64];
        if (!n || n > 64)
        {
            unlock();
            return K_WAIT_FAILED;
        }
        uint32_t readies = 0, first = ~0u;
        for (uint32_t i = 0; i < n; ++i)
        {
            objs[i] = get(handles[i]);
            if (!objs[i] || objs[i]->kind < K_EVENT || objs[i]->kind > K_THREAD)
            {
                unlock();
                return K_WAIT_FAILED;
            }
            if (ready(objs[i], tid))
            {
                readies++;
                if (first == ~0u)
                    first = i;
            }
        }
        if (all ? readies == n : readies > 0)
        {
            if (all)
                for (uint32_t i = 0; i < n; ++i)
                    take(objs[i], tid);
            else
                take(objs[first], tid);
            unlock();
            return all ? K_WAIT_OBJECT_0 : K_WAIT_OBJECT_0 + first;
        }
        uint32_t e = g_epoch;
        unlock();
        uint64_t now = rt_monotonic_ns();
        if (now >= deadline)
            return K_WAIT_TIMEOUT;
        uint64_t left = deadline == ~0ull ? ~0u : (deadline - now + 999999u) / 1000000u;
        int held = gt_holds();
        if (held)
            gt_unlock();
        plat_wait32_ms(&g_epoch, e, left > 0xFFFFFFFEu ? ~0u : (uint32_t)left);
        if (held)
            gt_lock();
    }
}

/* --- threads ------------------------------------------------------------------------------------ */
typedef struct ThreadCtx
{
    uint32_t handle, start, param;
    volatile uint32_t tid;
    volatile uint32_t suspend;
    volatile uint32_t doomed; /* TerminateThread asked: it ends at its next safe point */
    volatile int in_guest;    /* running the guest's code: c->exit is set */
    uint32_t exit_code;
    jmp_buf exit;
} ThreadCtx;

static RT_TLS ThreadCtx* t_ctx;

static int self_doomed(void) { return t_ctx && t_ctx->doomed; }

static void thread_main(void* p)
{
    ThreadCtx* c = (ThreadCtx*)p;
    t_ctx = c;
    c->tid = plat_thread_id();
    plat_wake_all32(&c->tid);
    for (uint32_t s = c->suspend; s && !c->doomed; s = c->suspend)
        plat_wait32(&c->suspend, s);
    uint32_t code = c->exit_code;
    if (!c->doomed)
    {
        if (!setjmp(c->exit))
        {
            c->in_guest = 1;
            code = guest_call(c->start, 1, &c->param);
        }
        else
            code = c->exit_code; /* ExitThread, or ended (below): the guest lock released before the jump */
    }
    c->in_guest = 0;
    gt_exit_self();
    lock();
    KObject* o = get(c->handle);
    if (o && o->kind == K_THREAD && o->data == c)
    {
        o->signaled = 1;
        c->exit_code = code;
    }
    unlock();
    k_poke();
    k_close(c->handle); /* the thread's own reference */
}

static void thread_close(void* p)
{
    free(p);
}

uint32_t k_thread_create(uint32_t start, uint32_t param, int suspended, uint32_t* tid)
{
    ThreadCtx* c = (ThreadCtx*)calloc(1, sizeof *c);
    c->start = start;
    c->param = param;
    c->suspend = suspended ? 1 : 0;
    c->exit_code = 0x103; /* STILL_ACTIVE */
    uint32_t h = k_new(K_THREAD, c, thread_close);
    c->handle = k_duplicate(h); /* the thread holds one reference, the creator the other */
    if (!plat_thread_start(thread_main, c))
    {
        k_close(c->handle);
        k_close(h);
        return 0;
    }
    int held = gt_holds();
    if (held)
        gt_unlock();
    while (!c->tid)
        plat_wait32(&c->tid, 0);
    if (held)
        gt_lock();
    if (tid)
        *tid = c->tid;
    return h;
}

uint32_t k_thread_self(void)
{
    ThreadCtx* c = t_ctx;
    if (!c)
    {
        /* a thread the guest did not create (the main thread): an object of its own, made once and
         * kept, which no wait ever sees signalled while the process lives */
        c = (ThreadCtx*)calloc(1, sizeof *c);
        c->tid = plat_thread_id();
        c->exit_code = 0x103; /* STILL_ACTIVE */
        c->handle = k_new(K_THREAD, c, thread_close);
        t_ctx = c;
    }
    return k_duplicate(c->handle);
}

int k_thread_resume(uint32_t h, uint32_t* previous)
{
    ThreadCtx* c = (ThreadCtx*)k_data(h, K_THREAD);
    if (!c)
        return 0;
    uint32_t s = c->suspend;
    if (previous)
        *previous = s;
    if (s)
    {
        c->suspend = s - 1;
        plat_wake_all32(&c->suspend);
    }
    return 1;
}

/* --- SuspendThread and TerminateThread --------------------------------------------------------------
 * Guest threads take turns with the guest lock, so while one asks, the other isn't running the
 * guest's code: it's waiting for the lock, or in a call. It takes the ask up at its next safe point
 * (k_thread_checkpoint): a loop's back edge (the lock's yield; the flag below sends it there), or the
 * return from an imported call; a wait (k_wait) gives up at once for an ended thread. Suspended, it
 * gives up the lock until resumed; ended, it leaves through c->exit, as ExitThread does. Both points
 * are in the translation's own frames, not inside a callback a shim made (thunk_depth), so no host
 * state is left behind. EV Nova CE suspends and then ends its movie thread as it quits (ExitMovies);
 * the data that thread reads is freed in between, so it mustn't run on. */
volatile uint32_t k_thread_asks;

static void ask(void)
{
    k_thread_asks = 1;
    rt_lock_contended = 1; /* its next back edge is a safe point */
}

int k_thread_suspend(uint32_t h, uint32_t* previous)
{
    ThreadCtx* c = (ThreadCtx*)k_data(h, K_THREAD);
    if (!c)
        return 0;
    uint32_t s = c->suspend;
    if (previous)
        *previous = s;
    c->suspend = s + 1;
    ask();
    if (c == t_ctx)
        k_thread_checkpoint();
    return 1;
}

int k_thread_terminate(uint32_t h, uint32_t code)
{
    ThreadCtx* c = (ThreadCtx*)k_data(h, K_THREAD);
    if (!c)
        return 0;
    if (c == t_ctx)
        k_thread_exit(code);
    lock();
    c->exit_code = code;
    c->doomed = 1;
    /* signalled now, as Windows has it: a wait on the thread goes on while it gets to its safe point */
    KObject* o = get(c->handle);
    if (o && o->kind == K_THREAD && o->data == c)
        o->signaled = 1;
    unlock();
    ask();
    plat_wake_all32(&c->suspend);
    k_poke(); /* out of a wait */
    return 1;
}

int thunk_depth(void);

void k_thread_checkpoint(void)
{
    ThreadCtx* c = t_ctx;
    if (!c || !c->in_guest || thunk_depth())
        return;
    while (c->suspend && !c->doomed)
    {
        uint32_t s = c->suspend;
        int held = gt_holds();
        if (held)
            gt_unlock();
        plat_wait32(&c->suspend, s);
        if (held)
            gt_lock();
    }
    if (c->doomed)
        k_thread_exit(c->exit_code);
}

/* A fault (SIGBUS, SIGSEGV) on a thread the game had suspended or ended, before its safe point: on
 * Windows it wouldn't have been running, so it ends there instead of taking the game with it. 0: not
 * such a thread, and the crash is real. Called from the crash handler. */
int k_thread_fault(void)
{
    ThreadCtx* c = t_ctx;
    if (!c || !c->in_guest || !(c->doomed || c->suspend))
        return 0;
    static const char msg[] = "[recomp] a thread the game had suspended or ended faulted before stopping: it ends there\n";
    (void)!write(2, msg, sizeof msg - 1);
    if (!c->doomed)
        c->exit_code = 1;
    k_thread_exit(c->exit_code);
    return 1;
}

int k_thread_exit_code(uint32_t h, uint32_t* code)
{
    ThreadCtx* c = (ThreadCtx*)k_data(h, K_THREAD);
    if (!c)
        return 0;
    *code = c->exit_code;
    return 1;
}

void k_thread_exit(uint32_t code)
{
    ThreadCtx* c = t_ctx;
    if (!c)
    {
        rt_log("[recomp] ExitThread(%u) on a thread the guest did not create: ending the process\n", code);
        exit((int)code);
    }
    c->exit_code = code;
    if (gt_holds())
        gt_unlock();
    longjmp(c->exit, 1); /* out through the translated frames, which are plain C */
}
