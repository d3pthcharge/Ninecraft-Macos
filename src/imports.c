/* Host implementations of the libc/libm/etc. symbols the game imports. */
#include "emu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/time.h>

#define S(a) ((const char *)g2h(a))
static inline float F(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
static inline uint64_t RF(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }

/* ---------- printf-style formatting over guest varargs ---------- */
int guest_format(char *out, size_t cap, const char *fmt, uint32_t *va) {
    size_t n = 0;
    int vi = 0;
#define PUT(str) do { const char *_s = (str); while (*_s && n + 1 < cap) out[n++] = *_s++; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { if (n + 1 < cap) out[n++] = *fmt; continue; }
        fmt++;
        if (*fmt == '%') { if (n + 1 < cap) out[n++] = '%'; continue; }
        char spec[32]; int sl = 0; int ll = 0;
        spec[sl++] = '%';
        while (*fmt && strchr("-+ #0", *fmt) && sl < 20) spec[sl++] = *fmt++;
        if (*fmt == '*') { sl += snprintf(spec + sl, 12, "%d", (int)va[vi++]); fmt++; }
        else while (isdigit((unsigned char)*fmt) && sl < 24) spec[sl++] = *fmt++;
        if (*fmt == '.') {
            spec[sl++] = *fmt++;
            if (*fmt == '*') { sl += snprintf(spec + sl, 12, "%d", (int)va[vi++]); fmt++; }
            else while (isdigit((unsigned char)*fmt) && sl < 28) spec[sl++] = *fmt++;
        }
        while (*fmt && strchr("hlLzjtq", *fmt)) { if (*fmt == 'l' && fmt[1] == 'l') { ll = 1; fmt++; } if (*fmt == 'q') ll = 1; fmt++; }
        char conv = *fmt;
        if (!conv) break;
        char tmp[512];
        switch (conv) {
        case 'd': case 'i':
            if (ll) { int64_t v = (int64_t)(va[vi] | ((uint64_t)va[vi + 1] << 32)); vi += 2; strcpy(spec + sl, "lld"); snprintf(tmp, sizeof tmp, spec, (long long)v); }
            else { strcpy(spec + sl, "d"); snprintf(tmp, sizeof tmp, spec, (int)va[vi++]); }
            PUT(tmp); break;
        case 'u': case 'x': case 'X': case 'o':
            if (ll) { uint64_t v = va[vi] | ((uint64_t)va[vi + 1] << 32); vi += 2; spec[sl] = 'l'; spec[sl + 1] = 'l'; spec[sl + 2] = conv; spec[sl + 3] = 0; snprintf(tmp, sizeof tmp, spec, (unsigned long long)v); }
            else { spec[sl] = conv; spec[sl + 1] = 0; snprintf(tmp, sizeof tmp, spec, (unsigned)va[vi++]); }
            PUT(tmp); break;
        case 'c': spec[sl] = 'c'; spec[sl + 1] = 0; snprintf(tmp, sizeof tmp, spec, (int)va[vi++]); PUT(tmp); break;
        case 's': { gaddr p = va[vi++]; const char *s = p ? S(p) : "(null)"; if (!s) s = "(bad)"; spec[sl] = 's'; spec[sl + 1] = 0; snprintf(tmp, sizeof tmp, spec, s); PUT(tmp); break; }
        case 'p': snprintf(tmp, sizeof tmp, "0x%x", va[vi++]); PUT(tmp); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            uint64_t b = va[vi] | ((uint64_t)va[vi + 1] << 32); vi += 2; double d; memcpy(&d, &b, 8);
            spec[sl] = conv; spec[sl + 1] = 0; snprintf(tmp, sizeof tmp, spec, d); PUT(tmp); break; }
        case 'n': vi++; break;
        default: break;
        }
    }
    out[n] = 0;
    return (int)n;
}

/* ---------- memory / string ---------- */
static uint64_t i_malloc(uint32_t *a) { return emu_malloc(a[0]); }
static uint64_t i_free(uint32_t *a) { emu_free(a[0]); return 0; }
static uint64_t i_realloc(uint32_t *a) { return emu_realloc(a[0], a[1]); }
static uint64_t i_memcpy(uint32_t *a) { memmove(g2h(a[0]), g2h(a[1]), a[2]); return a[0]; }
static uint64_t i_memset(uint32_t *a) { memset(g2h(a[0]), (int)a[1], a[2]); return a[0]; }
static uint64_t i_memcmp(uint32_t *a) { return (uint32_t)memcmp(g2h(a[0]), g2h(a[1]), a[2]); }
static uint64_t i_memchr(uint32_t *a) { void *r = memchr(g2h(a[0]), (int)a[1], a[2]); return r ? a[0] + (uint32_t)((uint8_t *)r - (uint8_t *)g2h(a[0])) : 0; }
static uint64_t i_strlen(uint32_t *a) { return strlen(S(a[0])); }
static uint64_t i_strcmp(uint32_t *a) { return (uint32_t)strcmp(S(a[0]), S(a[1])); }
static uint64_t i_strcasecmp(uint32_t *a) { return (uint32_t)strcasecmp(S(a[0]), S(a[1])); }
static uint64_t i_strncasecmp(uint32_t *a) { return (uint32_t)strncasecmp(S(a[0]), S(a[1]), a[2]); }
static uint64_t i_strcpy(uint32_t *a) { strcpy(g2h(a[0]), S(a[1])); return a[0]; }
static uint64_t i_strncpy(uint32_t *a) { strncpy(g2h(a[0]), S(a[1]), a[2]); return a[0]; }
static uint64_t i_strcat(uint32_t *a) { strcat(g2h(a[0]), S(a[1])); return a[0]; }
static uint64_t i_strchr(uint32_t *a) { const char *b = S(a[0]); const char *r = strchr(b, (int)a[1]); return r ? a[0] + (uint32_t)(r - b) : 0; }
static uint64_t i_strstr(uint32_t *a) { const char *b = S(a[0]); const char *r = strstr(b, S(a[1])); return r ? a[0] + (uint32_t)(r - b) : 0; }
static uint64_t i_atoi(uint32_t *a) { return (uint32_t)atoi(S(a[0])); }
static uint64_t i_strerror(uint32_t *a) { (void)a; static gaddr p; if (!p) p = emu_strdup_guest("error"); return p; }

/* ---------- ctype ---------- */
#define CT(name, fn) static uint64_t i_##name(uint32_t *a) { int c = (int)a[0]; return (c >= 0 && c < 128) ? (uint32_t)(fn(c) != 0) : 0; }
CT(isalpha, isalpha) CT(iscntrl, iscntrl) CT(islower, islower) CT(isprint, isprint) CT(ispunct, ispunct)
CT(isspace, isspace) CT(isupper, isupper) CT(isxdigit, isxdigit)
CT(iswalpha, isalpha) CT(iswcntrl, iscntrl) CT(iswdigit, isdigit) CT(iswlower, islower) CT(iswprint, isprint)
CT(iswpunct, ispunct) CT(iswspace, isspace) CT(iswupper, isupper) CT(iswxdigit, isxdigit)
static uint64_t i_tolower(uint32_t *a) { int c = (int)a[0]; return (uint32_t)((c >= 0 && c < 128) ? tolower(c) : c); }
static uint64_t i_toupper(uint32_t *a) { int c = (int)a[0]; return (uint32_t)((c >= 0 && c < 128) ? toupper(c) : c); }

/* ---------- math (cdecl: floats on the stack, result on st0) ---------- */
#define M1(name, fn) static uint64_t i_##name(uint32_t *a) { return RF(fn(F(a[0]))); }
M1(sinf, sinf) M1(cosf, cosf) M1(atanf, atanf) M1(ceilf, ceilf) M1(floorf, floorf) M1(logf, logf) M1(sqrtf, sqrtf)
static uint64_t i_atan2f(uint32_t *a) { return RF(atan2f(F(a[0]), F(a[1]))); }
static uint64_t i_fmodf(uint32_t *a) { return RF(fmodf(F(a[0]), F(a[1]))); }
static uint64_t i_powf(uint32_t *a) { return RF(powf(F(a[0]), F(a[1]))); }
static uint64_t i_div(uint32_t *a) { int n = (int)a[0], d = (int)a[1]; return (uint32_t)(n / d) | ((uint64_t)(uint32_t)(n % d) << 32); }

/* ---------- process / errno / logging ---------- */
static gaddr g_errno;
static uint64_t i_errno(uint32_t *a) { (void)a; if (!g_errno) { g_errno = emu_stub_alloc_data(4); } return g_errno; }
static uint64_t i_abort(uint32_t *a) { (void)a; fprintf(stderr, "[emu] guest abort()\n"); fflush(stderr); exit(134); }
static uint64_t i_exit(uint32_t *a) { fprintf(stderr, "[emu] guest exit(%d)\n", (int)a[0]); exit((int)a[0]); }
static uint64_t i_assert2(uint32_t *a) { fprintf(stderr, "[emu] guest assert: %s:%d %s: %s\n", S(a[0]), (int)a[1], S(a[2]), S(a[3])); exit(134); }
static uint64_t i_stack_chk_fail(uint32_t *a) { (void)a; fprintf(stderr, "[emu] guest stack smashing detected\n"); exit(134); }
static uint64_t i_cxa_atexit(uint32_t *a) { (void)a; return 0; }
static uint64_t i_nop0(uint32_t *a) { (void)a; return 0; }
static uint64_t i_log_print(uint32_t *a) {
    char buf[1024]; guest_format(buf, sizeof buf, S(a[2]), a + 3);
    fprintf(stderr, "[guest:%s] %s\n", a[1] ? S(a[1]) : "?", buf); return 0; }

/* ---------- stdio on the standard streams only ---------- */
static gaddr g_sF;                                   /* bionic FILE[3], 84 bytes each */
#define BIONIC_FILE_SIZE 84
#define stream_of files_stream
gaddr imports_sF(void) { return g_sF; }
static uint64_t i_puts(uint32_t *a) { puts(S(a[0])); return 1; }
static uint64_t i_putchar(uint32_t *a) { putchar((int)a[0]); return a[0]; }
static uint64_t i_printf(uint32_t *a) { char b[2048]; int n = guest_format(b, sizeof b, S(a[0]), a + 1); fputs(b, stdout); return (uint32_t)n; }
static uint64_t i_fprintf(uint32_t *a) { char b[2048]; FILE *f = stream_of(a[0]); int n = guest_format(b, sizeof b, S(a[1]), a + 2); if (f) fputs(b, f); return (uint32_t)n; }
static uint64_t i_snprintf(uint32_t *a) { char *o = g2h(a[0]); char b[8192]; int n = guest_format(b, sizeof b, S(a[2]), a + 3); if (a[1]) { size_t c = a[1] - 1 < (size_t)n ? a[1] - 1 : (size_t)n; memcpy(o, b, c); o[c] = 0; } return (uint32_t)n; }
static uint64_t i_sprintf(uint32_t *a) { char *o = g2h(a[0]); int n = guest_format(o, 1 << 16, S(a[1]), a + 2); return (uint32_t)n; }
static uint64_t i_vsnprintf(uint32_t *a) { char *o = g2h(a[0]); char b[8192]; int n = guest_format(b, sizeof b, S(a[2]), (uint32_t *)g2h(a[3])); if (a[1]) { size_t c = a[1] - 1 < (size_t)n ? a[1] - 1 : (size_t)n; memcpy(o, b, c); o[c] = 0; } return (uint32_t)n; }

/* ---------- time / system ---------- */
static uint64_t i_gettimeofday(uint32_t *a) { struct timeval tv; gettimeofday(&tv, NULL); if (a[0]) { uint32_t *o = g2h(a[0]); o[0] = (uint32_t)tv.tv_sec; o[1] = (uint32_t)tv.tv_usec; } return 0; }
static uint64_t i_time(uint32_t *a) { uint32_t t = (uint32_t)time(NULL); if (a[0]) *(uint32_t *)g2h(a[0]) = t; return t; }
static uint64_t i_sysconf(uint32_t *a) { switch (a[0]) { case 0x27: return 4096; case 0x60: case 0x61: return 2; default: return 1; } }

/* ---------- pthread_once (the rest is in thread.c) ---------- */
static uint64_t i_pthread_once(uint32_t *a) {
    uint32_t *once = g2h(a[0]);
    if (*once == 0) { *once = 1; emu_call(a[1], 0); }
    return 0;
}

/* ---------- parsing ---------- */
static uint64_t i_sscanf(uint32_t *a) {             /* one host sscanf per conversion */
    const char *in = S(a[0]), *fmt = S(a[1]); uint32_t *va = a + 2; int got = 0, pos = 0;
    while (*fmt) {
        if (*fmt != '%') {
            if (isspace((unsigned char)*fmt)) { while (isspace((unsigned char)in[pos])) pos++; fmt++; continue; }
            if (in[pos] != *fmt) break;
            pos++; fmt++; continue;
        }
        fmt++; char spec[32] = "%"; int k = 1, suppress = 0, n = 0;
        if (*fmt == '*') { suppress = 1; fmt++; }
        while (isdigit((unsigned char)*fmt) && k < 16) spec[k++] = *fmt++;
        while (*fmt && strchr("hlL", *fmt)) fmt++;
        char c = *fmt++; if (!c) break;
        if (c == 'n') { if (!suppress) *(int32_t *)g2h(*va++) = pos; continue; }
        if (suppress) spec[k++] = '*';
        spec[k++] = c; strcpy(spec + k, "%n");
        if (c != 'c') while (isspace((unsigned char)in[pos])) pos++;
        if (suppress) sscanf(in + pos, spec, &n);
        else if (sscanf(in + pos, spec, g2h(*va), &n) != 1) break;
        else { va++; got++; }
        if (!n) break;
        pos += n;
    }
    return (uint32_t)got;
}
static uint64_t i_strtok(uint32_t *a) {
    static gaddr save;
    gaddr p = a[0] ? a[0] : save; if (!p) return 0;
    const char *d = S(a[1]);
    char *s = g2h(p); size_t skip = strspn(s, d); s += skip; p += (gaddr)skip;
    if (!*s) { save = 0; return 0; }
    size_t len = strcspn(s, d);
    if (s[len]) { s[len] = 0; save = p + (gaddr)len + 1; } else save = 0;
    return p;
}
static uint64_t i_strtoull(uint32_t *a) { char *e; const char *s = S(a[0]); uint64_t v = strtoull(s, &e, (int)a[2]); if (a[1]) *(uint32_t *)g2h(a[1]) = a[0] + (uint32_t)(e - s); return v; }
static uint64_t i_strtol(uint32_t *a) { char *e; const char *s = S(a[0]); long v = strtol(s, &e, (int)a[2]); if (a[1]) *(uint32_t *)g2h(a[1]) = a[0] + (uint32_t)(e - s); return (uint32_t)v; }

/* ---------- wide strings (guest wchar_t is 32-bit) ---------- */
static uint64_t i_wcslen(uint32_t *a) { uint32_t *w = g2h(a[0]); uint32_t n = 0; while (w[n]) n++; return n; }
static uint64_t i_wmemmove(uint32_t *a) { memmove(g2h(a[0]), g2h(a[1]), (size_t)a[2] * 4); return a[0]; }
static uint64_t i_wmemset(uint32_t *a) { uint32_t *d = g2h(a[0]); for (uint32_t i = 0; i < a[2]; i++) d[i] = a[1]; return a[0]; }
static uint64_t i_wcscmp(uint32_t *a) { uint32_t *x = g2h(a[0]), *y = g2h(a[1]); while (*x && *x == *y) { x++; y++; } return (uint32_t)((*x > *y) - (*x < *y)); }
static uint64_t i_wcsncpy(uint32_t *a) { uint32_t *d = g2h(a[0]), *s = g2h(a[1]); uint32_t i = 0; for (; i < a[2] && s[i]; i++) d[i] = s[i]; for (; i < a[2]; i++) d[i] = 0; return a[0]; }
static uint64_t i_neg1(uint32_t *a) { (void)a; return (uint32_t)-1; }

/* ---------- table ---------- */
#define I(n)  { #n, i_##n, RET_INT }
#define IF(n) { #n, i_##n, RET_FLT }
static const Imp imps[] = {
    I(malloc), I(free), I(realloc), I(memcpy), {"memmove", i_memcpy, RET_INT}, I(memset), I(memcmp), I(memchr),
    I(strlen), I(strcmp), I(strcasecmp), I(strncasecmp), I(strcpy), I(strncpy), I(strcat), I(strchr), I(strstr),
    I(atoi), I(strerror),
    I(isalpha), I(iscntrl), I(islower), I(isprint), I(ispunct), I(isspace), I(isupper), I(isxdigit),
    I(iswalpha), I(iswcntrl), I(iswdigit), I(iswlower), I(iswprint), I(iswpunct), I(iswspace), I(iswupper), I(iswxdigit),
    I(tolower), I(toupper), {"towlower", i_tolower, RET_INT}, {"towupper", i_toupper, RET_INT},
    IF(sinf), IF(cosf), IF(atanf), IF(ceilf), IF(floorf), IF(logf), IF(sqrtf), IF(atan2f), IF(fmodf), IF(powf), I(div),
    {"__errno", i_errno, RET_INT}, I(abort), I(exit), {"__assert2", i_assert2, RET_INT},
    {"__stack_chk_fail", i_stack_chk_fail, RET_INT}, {"__cxa_atexit", i_cxa_atexit, RET_INT}, {"__cxa_finalize", i_nop0, RET_INT},
    {"__android_log_print", i_log_print, RET_INT},
    I(puts), I(putchar), I(printf), I(fprintf), I(snprintf), I(sprintf), I(vsnprintf),
    I(gettimeofday), I(time), I(sysconf), I(sscanf), I(strtok), I(strtoull), I(strtol),
    {"pthread_once", i_pthread_once, RET_INT},
    /* single guest thread: locking is a no-op */
    {"pthread_mutex_init", i_nop0, RET_INT}, 
    {"pthread_mutex_destroy", i_nop0, RET_INT}, {"pthread_mutexattr_init", i_nop0, RET_INT}, {"pthread_mutexattr_destroy", i_nop0, RET_INT},
    {"pthread_cond_init", i_nop0, RET_INT}, {"pthread_cond_destroy", i_nop0, RET_INT}, 
    I(wcslen), I(wmemmove), {"wmemcpy", i_wmemmove, RET_INT}, I(wmemset), I(wcscmp), I(wcsncpy),
    {"fcntl", i_nop0, RET_INT},
    {"pthread_key_delete", i_nop0, RET_INT}, {"dl_iterate_phdr", i_nop0, RET_INT}, {"bsd_signal", i_nop0, RET_INT},
    { NULL, NULL, 0 }
};

gaddr imports_resolve(const char *name, int is_data) {
    if (is_data) {
        if (!strcmp(name, "__sF")) {
            if (!g_sF) { g_sF = emu_stub_alloc_data(3 * BIONIC_FILE_SIZE); }
            return g_sF;
        }
        if (!strcmp(name, "__stack_chk_guard")) {
            static gaddr g; if (!g) { g = emu_stub_alloc_data(4); *(uint32_t *)g2h(g) = 0xC0FFEE00u; } return g;
        }
        if (!strcmp(name, "_tolower_tab_")) {            /* const short *_tolower_tab_; table[c + 1] */
            static gaddr ptr;
            if (!ptr) {
                gaddr tab = emu_stub_alloc_data(257 * 2); ptr = emu_stub_alloc_data(4);
                int16_t *t = g2h(tab); t[0] = -1;
                for (int i = 0; i < 256; i++) t[i + 1] = (int16_t)(i < 128 ? tolower(i) : i);
                *(uint32_t *)g2h(ptr) = tab;
            }
            return ptr;
        }
        if (!strncmp(name, "SL_IID_", 7)) {              /* SLInterfaceID is a pointer to an IID struct */
            static struct { char n[32]; gaddr p; } seen[16]; static int ns;
            for (int i = 0; i < ns; i++) if (!strcmp(seen[i].n, name)) return seen[i].p;
            gaddr obj = emu_stub_alloc_data(16);
            gaddr ptr = emu_stub_alloc_data(4);
            uint32_t *o = g2h(obj); o[0] = (uint32_t)(uintptr_t)strlen(name);   /* unique-ish placeholder */
            *(uint32_t *)g2h(ptr) = obj;
            if (ns < 16) { snprintf(seen[ns].n, 32, "%s", name); seen[ns++].p = ptr; }
            return ptr;
        }
        fprintf(stderr, "[emu] unknown data import: %s\n", name);
        return emu_stub_alloc_data(64);
    }
    static const Imp *const tables[] = { thread_imps, imps, gfx_imps, file_imps, audio_imps };
    for (unsigned t = 0; t < 5; t++)
        for (const Imp *p = tables[t]; p->name; p++)
            if (!strcmp(p->name, name)) return emu_register_stub(p->name, p->fn, p->ret);
    return emu_register_stub(name, NULL, RET_INT);      /* logs once when called */
}
