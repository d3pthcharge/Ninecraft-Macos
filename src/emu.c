/* Emulator core: guest memory, heap, stub dispatch, guest function calls. */
#include "emu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sys/mman.h>

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

uc_engine *g_uc;
uint32_t emu_last_edx;

typedef struct { gaddr base; size_t size; uint8_t *host; } Region;
static Region regions[8];
static int nregions;

#define SLOT_SIZE   16u
#define SLOT_COUNT  4096u
#define SLOT_AREA   (SLOT_SIZE * SLOT_COUNT)       /* 64 KiB of code stubs */
#define RET_ADDR    G_STUB_BASE                    /* slot 0: "return to host" */

typedef struct { const char *name; StubFn fn; int ret; int warned; unsigned calls; } Stub;
static Stub stubs[SLOT_COUNT];
static unsigned nstubs = 1;                        /* slot 0 reserved */
static gaddr data_cursor = G_STUB_BASE + SLOT_AREA;

/* heap: power-of-two size classes with free lists; 16-byte header holds class size */
static gaddr heap_cursor = G_HEAP_BASE;
static gaddr freelist[32];
int emu_depth;                                     /* nested emulation depth */

static int map_region(gaddr base, size_t size, int prot) {
    uint8_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) { perror("mmap"); return -1; }
    uc_err e = uc_mem_map_ptr(g_uc, base, size, prot, p);
    if (e != UC_ERR_OK) { fprintf(stderr, "uc_mem_map_ptr: %s\n", uc_strerror(e)); return -1; }
    regions[nregions++] = (Region){ base, size, p };
    return 0;
}

void *g2h(gaddr a) {
    for (int i = 0; i < nregions; i++)
        if (a >= regions[i].base && (uint64_t)a - regions[i].base < regions[i].size)
            return regions[i].host + (a - regions[i].base);
    return NULL;
}

gaddr emu_stub_alloc_data(size_t n) {
    gaddr p = (data_cursor + 15u) & ~15u;
    data_cursor = p + (gaddr)n;
    if (data_cursor > G_STUB_BASE + G_STUB_SIZE) { fprintf(stderr, "stub data exhausted\n"); abort(); }
    return p;
}

static void code_hook(uc_engine *uc, uint64_t addr, uint32_t size, void *ud) {
    (void)size; (void)ud;
    unsigned idx = (unsigned)((addr - G_STUB_BASE) / SLOT_SIZE);
    if (idx == 0 || idx >= nstubs) return;
    Stub *s = &stubs[idx];
    s->calls++;
    uint32_t esp, ret;
    uc_reg_read(uc, UC_X86_REG_ESP, &esp);
    uint32_t *sp = g2h(esp);
    ret = sp[0];
    uint64_t r;
    if (s->fn) {
        r = s->fn(sp + 1);
    } else {
        if (!s->warned) { fprintf(stderr, "[emu] UNIMPLEMENTED import: %s\n", s->name); s->warned = 1; }
        r = 0;
    }
    uint32_t eax = (uint32_t)r, edx = (uint32_t)(r >> 32);
    if (s->ret == RET_SRET) {
        eax = sp[1]; esp += 4;
        uc_reg_write(uc, UC_X86_REG_EAX, &eax);
    } else if (s->ret == RET_INT) {
        uc_reg_write(uc, UC_X86_REG_EAX, &eax);
        uc_reg_write(uc, UC_X86_REG_EDX, &edx);
    } else {
        double v;
        if (s->ret == RET_FLT) { float f; memcpy(&f, &eax, 4); v = f; }
        else { memcpy(&v, &r, 8); }
        emu_push_fpu(v);
    }
    esp += 4;
    uc_reg_write(uc, UC_X86_REG_ESP, &esp);
    uc_reg_write(uc, UC_X86_REG_EIP, &ret);
    threads_tick();
}

/* Push a value onto the x87 stack (cdecl returns floating point values in st0). */
void emu_push_fpu(double v) {
    uint64_t mant; uint16_t expo;                      /* x87 80-bit: 64-bit mantissa + sign/exponent */
    uint16_t sign = signbit(v) ? 0x8000 : 0;
    if (v == 0) { mant = 0; expo = sign; }
    else if (isinf(v)) { mant = 0x8000000000000000ull; expo = sign | 0x7FFF; }
    else if (isnan(v)) { mant = 0xC000000000000000ull; expo = 0x7FFF; }
    else {
        int e;
        double m = frexp(fabs(v), &e);                 /* m in [0.5,1) */
        mant = (uint64_t)ldexp(m, 64);                 /* explicit integer bit set */
        expo = sign | (uint16_t)(e - 1 + 16383);
    }
    char f80[10];
    memcpy(f80, &mant, 8); memcpy(f80 + 8, &expo, 2);
    uint16_t fpsw, fptag;
    uc_reg_read(g_uc, UC_X86_REG_FPSW, &fpsw);
    uc_reg_read(g_uc, UC_X86_REG_FPTAG, &fptag);
    unsigned top = (fpsw >> 11) & 7;
    top = (top - 1) & 7;
    fpsw = (uint16_t)((fpsw & ~(7u << 11)) | (top << 11));
    /* Unicorn's FP0..FP7 are physical registers; tag word: 2 bits per physical reg, 11 = empty */
    fptag &= (uint16_t)~(3u << (top * 2));
    uc_reg_write(g_uc, UC_X86_REG_FPSW, &fpsw);
    uc_reg_write(g_uc, UC_X86_REG_FP0 + top, f80);
    uc_reg_write(g_uc, UC_X86_REG_FPTAG, &fptag);
}

gaddr emu_register_stub(const char *name, StubFn fn, int ret) {
    if (nstubs >= SLOT_COUNT) { fprintf(stderr, "out of stub slots\n"); abort(); }
    unsigned i = nstubs++;
    stubs[i] = (Stub){ name, fn, ret, 0, 0 };
    return G_STUB_BASE + i * SLOT_SIZE;
}

int emu_init(void) {
    uc_err e = uc_open(UC_ARCH_X86, UC_MODE_32, &g_uc);
    if (e != UC_ERR_OK) { fprintf(stderr, "uc_open: %s\n", uc_strerror(e)); return -1; }
    if (map_region(G_STUB_BASE, G_STUB_SIZE, UC_PROT_ALL) || map_region(G_IMAGE_BASE, G_IMAGE_SIZE, UC_PROT_ALL) ||
        map_region(G_HEAP_BASE, G_HEAP_SIZE, UC_PROT_READ | UC_PROT_WRITE) ||
        map_region(G_STACK_TOP - G_STACK_SIZE, G_STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE))
        return -1;
    memset(g2h(G_STUB_BASE), 0x90, SLOT_AREA);       /* nop-filled slots, never really executed */
    uc_hook hh;
    e = uc_hook_add(g_uc, &hh, UC_HOOK_CODE, (void *)code_hook, NULL, G_STUB_BASE, G_STUB_BASE + SLOT_AREA - 1);
    if (e != UC_ERR_OK) { fprintf(stderr, "uc_hook_add: %s\n", uc_strerror(e)); return -1; }
    return 0;
}

/* ---- heap ---- */
static int class_of(size_t n) { int c = 4; while (((size_t)1 << c) < n) c++; return c; }

gaddr emu_malloc(size_t n) {
    if (n == 0) n = 1;
    int c = class_of(n);
    if (freelist[c]) {
        gaddr p = freelist[c];
        freelist[c] = *(gaddr *)g2h(p);
        return p;
    }
    size_t sz = (size_t)1 << c;
    gaddr p = heap_cursor + 16;
    if ((uint64_t)p + sz > (uint64_t)G_HEAP_BASE + G_HEAP_SIZE) return 0;
    heap_cursor = (gaddr)(p + sz);
    *(uint32_t *)g2h(p - 16) = (uint32_t)c;
    return p;
}

static size_t usable(gaddr p) { return (size_t)1 << *(uint32_t *)g2h(p - 16); }

void emu_free(gaddr p) {
    if (!p) return;
    int c = (int)*(uint32_t *)g2h(p - 16);
    *(gaddr *)g2h(p) = freelist[c];
    freelist[c] = p;
}

gaddr emu_realloc(gaddr p, size_t n) {
    if (!p) return emu_malloc(n);
    if (n <= usable(p)) return p;
    gaddr q = emu_malloc(n);
    if (!q) return 0;
    memcpy(g2h(q), g2h(p), usable(p));
    emu_free(p);
    return q;
}

gaddr emu_strdup_guest(const char *s) {
    size_t n = strlen(s) + 1;
    gaddr p = emu_malloc(n);
    memcpy(g2h(p), s, n);
    return p;
}

/* ---- calling guest code (cdecl). Re-entrant: stubs may call back into the guest. ---- */
uint32_t emu_call(gaddr fn, int nargs, ...) {
    uint32_t sp, saved_esp = 0, saved_eip = 0;
    if (emu_depth == 0) {
        sp = G_STACK_TOP - 256;
    } else {
        uc_reg_read(g_uc, UC_X86_REG_ESP, &saved_esp);
        uc_reg_read(g_uc, UC_X86_REG_EIP, &saved_eip);
        sp = saved_esp - 512;                          /* skip below the interrupted frame */
    }
    sp &= ~15u;
    sp -= (uint32_t)((nargs * 4 + 15) & ~15);          /* arg block, 16-byte aligned */
    va_list ap;
    va_start(ap, nargs);
    uint32_t *a = g2h(sp);
    for (int i = 0; i < nargs; i++) a[i] = va_arg(ap, uint32_t);
    va_end(ap);
    sp -= 4;
    *(uint32_t *)g2h(sp) = RET_ADDR;
    uc_reg_write(g_uc, UC_X86_REG_ESP, &sp);
    emu_depth++;
    uc_err e = uc_emu_start(g_uc, fn, RET_ADDR, 0, 0);
    emu_depth--;
    if (e != UC_ERR_OK) {
        uint32_t eip; uc_reg_read(g_uc, UC_X86_REG_EIP, &eip);
        fprintf(stderr, "[emu] fault: %s at eip=0x%08x (call 0x%08x)\n", uc_strerror(e), eip, fn);
        static const int rid[] = { UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
                                   UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP };
        static const char *rn[] = { "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp" };
        for (int i = 0; i < 8; i++) { uint32_t v; uc_reg_read(g_uc, rid[i], &v); fprintf(stderr, "  %s=%08x", rn[i], v); }
        fprintf(stderr, "\n");
        emu_fault = 1;
    }
    uint32_t eax, edx;
    uc_reg_read(g_uc, UC_X86_REG_EAX, &eax);
    uc_reg_read(g_uc, UC_X86_REG_EDX, &edx);
    emu_last_edx = edx;
    if (emu_depth > 0) {
        uc_reg_write(g_uc, UC_X86_REG_ESP, &saved_esp);
        uc_reg_write(g_uc, UC_X86_REG_EIP, &saved_eip);
    }
    return eax;
}

int emu_fault;

void gstr_init(gaddr obj, const char *s, size_t n) {
    uint32_t *o = g2h(obj);
    memset(o, 0, 24);
    gaddr buf = obj;
    if (n >= 16) { buf = emu_malloc(n + 1); o = g2h(obj); o[0] = buf + (uint32_t)n + 1; }
    memcpy(g2h(buf), s, n);
    ((char *)g2h(buf))[n] = 0;
    o[4] = buf + (uint32_t)n;
    o[5] = buf;
}
const char *gstr_get(gaddr obj) { return g2h(((uint32_t *)g2h(obj))[5]); }

void emu_dump_calls(void) {                      /* NC_STATS: busiest imports since the last dump */
    for (int k = 0; k < 8; k++) {
        unsigned best = 0;
        for (unsigned i = 1; i < nstubs; i++) if (stubs[i].calls > stubs[best].calls) best = i;
        if (!best) break;
        fprintf(stderr, "  %-28s %u\n", stubs[best].name, stubs[best].calls);
        stubs[best].calls = 0;
    }
    for (unsigned i = 1; i < nstubs; i++) stubs[i].calls = 0;
}
