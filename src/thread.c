/* Cooperative guest threads inside one emulator instance.
   Threads run from the host loop (threads_run) or nested while the main thread waits. They yield only at import
   calls (sleep, lock, wait, or after a time slice), so guest code is never interrupted mid-instruction stream. */
#include "emu.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>

#define MAXT 16
#define SLICE_US 8000
#define STACK_SZ (1u << 20)
enum { T_FREE, T_READY, T_SLEEP, T_MUTEX, T_COND, T_DONE };

typedef struct { int state; uc_context *ctx; gaddr obj, cond; uint64_t wake; uint32_t tls[128]; int started; gaddr entry, stack; } Thread;
static Thread th[MAXT];                  /* th[0] is the main thread */
static int cur;                          /* running thread */
static int base_depth;
static uint64_t slice_start;
uint64_t thread_main_wait_us;        /* NC_STATS: time the main thread spent waiting on locks */
static struct { gaddr addr; int owner, count; } mtx[1024];

static uint64_t now_us(void) { struct timeval t; gettimeofday(&t, NULL); return (uint64_t)t.tv_sec * 1000000u + t.tv_usec; }

static int mslot(gaddr a) {
    unsigned h = (a >> 2) % 1024;
    for (unsigned i = 0; i < 1024; i++, h = (h + 1) % 1024) {
        if (mtx[h].addr == a) return (int)h;
        if (!mtx[h].addr) { mtx[h].addr = a; return (int)h; }
    }
    fprintf(stderr, "[thread] mutex table full\n"); exit(1);
}
static int try_lock(gaddr m) {           /* all mutexes behave as recursive */
    int s = mslot(m);
    if (mtx[s].count && mtx[s].owner != cur) return 0;
    mtx[s].owner = cur; mtx[s].count++; return 1;
}
static void unlock(gaddr m) { int s = mslot(m); if (mtx[s].count && mtx[s].owner == cur) mtx[s].count--; }

/* Resume thread i until it yields or finishes. */
static void resume(int i) {
    Thread *t = &th[i];
    int prev = cur;
    if (t->state == T_SLEEP) { if (now_us() < t->wake) return; t->state = T_READY; }
    if (t->state == T_COND) { if (!t->wake || now_us() < t->wake) return; t->state = T_MUTEX; }   /* timed wait expired */
    if (t->state == T_MUTEX) { cur = i; int got = try_lock(t->obj); cur = prev; if (!got) return; t->state = T_READY; }
    if (t->state != T_READY) return;

    uc_context *back; uc_context_alloc(g_uc, &back); uc_context_save(g_uc, back);
    int saved_base = base_depth; uint64_t saved_slice = slice_start;
    cur = i;
    uint32_t eip;
    if (!t->started) {
        t->started = 1;
        uint32_t sp = t->stack + STACK_SZ - 64;
        uint32_t *s = g2h(sp); s[0] = G_STUB_BASE; s[1] = t->obj;   /* return address, argument */
        uc_reg_write(g_uc, UC_X86_REG_ESP, &sp);
        eip = t->entry;
    } else {
        uc_context_restore(g_uc, t->ctx);
        uc_reg_read(g_uc, UC_X86_REG_EIP, &eip);
    }
    base_depth = emu_depth + 1;
    slice_start = now_us();
    emu_depth++;
    uc_err e = uc_emu_start(g_uc, eip, G_STUB_BASE, 0, 0);
    emu_depth--;
    uc_reg_read(g_uc, UC_X86_REG_EIP, &eip);
    if (e != UC_ERR_OK) { fprintf(stderr, "[thread %d] fault: %s at 0x%08x\n", i, uc_strerror(e), eip); emu_fault = 1; t->state = T_DONE; }
    else if (eip == G_STUB_BASE) { t->state = T_DONE; fprintf(stderr, "[thread %d] finished\n", i); }
    else uc_context_save(g_uc, t->ctx);
    cur = prev; base_depth = saved_base; slice_start = saved_slice;
    uc_context_restore(g_uc, back); uc_context_free(back);
}

void threads_run(void) { for (int i = 1; i < MAXT; i++) if (i != cur && th[i].state != T_FREE) resume(i); }

/* Called after every import: preempt a guest thread whose slice is used up. */
void threads_tick(void) { if (cur && emu_depth == base_depth && now_us() - slice_start > SLICE_US) uc_emu_stop(g_uc); }

static void block(int state) { th[cur].state = state; uc_emu_stop(g_uc); }

static void lock_blocking(gaddr m) {
    if (try_lock(m)) return;
    if (cur) { th[cur].obj = m; block(T_MUTEX); return; }
    uint64_t t0 = now_us();
    while (!try_lock(m) && !emu_fault) { threads_run(); usleep(100); }
    thread_main_wait_us += now_us() - t0;
}

static uint64_t i_create(uint32_t *a) {   /* (pthread_t *, attr, fn, arg) */
    for (int i = 1; i < MAXT; i++) if (th[i].state == T_FREE || th[i].state == T_DONE) {
        Thread *t = &th[i];
        if (!t->ctx) { uc_context_alloc(g_uc, &t->ctx); }
        if (!t->stack) t->stack = emu_malloc(STACK_SZ);
        t->state = T_READY; t->started = 0; t->entry = a[2]; t->obj = a[3]; memset(t->tls, 0, sizeof t->tls);
        *(uint32_t *)g2h(a[0]) = (uint32_t)i + 1;
        fprintf(stderr, "[thread %d] created, entry 0x%08x\n", i, a[2]);
        return 0;
    }
    return 11;                             /* EAGAIN */
}
static uint64_t i_join(uint32_t *a) {
    int i = (int)a[0] - 1;
    if (i <= 0 || i >= MAXT) return 0;
    if (cur) { fprintf(stderr, "[thread] join from a secondary thread is not supported\n"); return 0; }
    while (th[i].state != T_DONE && th[i].state != T_FREE && !emu_fault) { threads_run(); usleep(100); }
    if (a[1]) *(uint32_t *)g2h(a[1]) = 0;
    return 0;
}
static uint64_t i_lock(uint32_t *a)   { lock_blocking(a[0]); return 0; }
static uint64_t i_unlock(uint32_t *a) { unlock(a[0]); return 0; }
static uint64_t i_self(uint32_t *a)   { (void)a; return (uint32_t)cur + 1; }
static void wait_cond(gaddr c, gaddr m, uint64_t deadline) {
    unlock(m);
    th[cur].cond = c; th[cur].obj = m; th[cur].wake = deadline;
    if (cur) { block(T_COND); return; }
    th[0].state = T_COND;
    while (th[0].state == T_COND && !(deadline && now_us() >= deadline) && !emu_fault) { threads_run(); usleep(100); }
    th[0].state = T_READY;
    lock_blocking(m);
}
static uint64_t i_cond_wait(uint32_t *a) { wait_cond(a[0], a[1], 0); return 0; }
static uint64_t i_cond_timed(uint32_t *a) {
    uint32_t *ts = g2h(a[2]);
    wait_cond(a[0], a[1], (uint64_t)ts[0] * 1000000u + ts[1] / 1000);
    return 0;
}
static uint64_t i_broadcast(uint32_t *a) {
    for (int i = 0; i < MAXT; i++) if (th[i].state == T_COND && th[i].cond == a[0]) th[i].state = i ? T_MUTEX : T_READY;
    return 0;
}
static uint64_t i_usleep(uint32_t *a) {
    if (cur) { th[cur].wake = now_us() + a[0]; block(T_SLEEP); return 0; }
    threads_run(); usleep(a[0]); return 0;
}
static uint32_t nkeys = 1;
static uint64_t i_key_create(uint32_t *a) { *(uint32_t *)g2h(a[0]) = nkeys++; return 0; }
static uint64_t i_getspecific(uint32_t *a) { return a[0] < 128 ? th[cur].tls[a[0]] : 0; }
static uint64_t i_setspecific(uint32_t *a) { if (a[0] < 128) th[cur].tls[a[0]] = a[1]; return 0; }
static uint64_t i_zero(uint32_t *a) { (void)a; return 0; }

#define P(n, f) { "pthread_" n, f, RET_INT }
const Imp thread_imps[] = {
    P("create", i_create), P("join", i_join), P("mutex_lock", i_lock), P("mutex_unlock", i_unlock), P("self", i_self),
    P("cond_wait", i_cond_wait), P("cond_timedwait", i_cond_timed), P("cond_broadcast", i_broadcast),
    P("key_create", i_key_create), P("getspecific", i_getspecific), P("setspecific", i_setspecific),
    P("attr_init", i_zero), P("attr_destroy", i_zero), P("attr_setdetachstate", i_zero),
    P("attr_setstacksize", i_zero), P("attr_setschedparam", i_zero),
    { "usleep", i_usleep, RET_INT },
    { NULL, NULL, 0 }
};
