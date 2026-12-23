#ifndef EMU_H
#define EMU_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <unicorn/unicorn.h>

typedef uint32_t gaddr;

/* Guest address-space layout (32-bit guest inside a 64-bit host) */
#define G_IMAGE_BASE   0x10000000u
#define G_IMAGE_SIZE   0x01000000u  /* 16 MiB, library image */
#define G_STUB_BASE    0x0F000000u
#define G_STUB_SIZE    0x00100000u  /* stubs + small data objects */
#define G_HEAP_BASE    0x20000000u
#define G_HEAP_SIZE    0x20000000u  /* 512 MiB, lazily committed */
#define G_STACK_TOP    0x80000000u
#define G_STACK_SIZE   0x00800000u  /* 8 MiB main stack */

extern uc_engine *g_uc;
extern int emu_fault;                   /* set when guest code faulted */

int       emu_init(void);
void     *g2h(gaddr a);                 /* guest -> host pointer (NULL if unmapped) */
gaddr     emu_stub_alloc_data(size_t n);/* permanent guest data in stub region */
gaddr     emu_malloc(size_t n);
void      emu_free(gaddr p);
gaddr     emu_realloc(gaddr p, size_t n);
gaddr     emu_strdup_guest(const char *s);

/* call a guest cdecl function, returns eax (edx via emu_last_edx). Re-entrant. */
uint32_t  emu_call(gaddr fn, int nargs, ...);
extern uint32_t emu_last_edx;

/* Host stubs: receive a pointer to the guest's stack arguments (a[0] = first arg),
   return eax (low 32) / edx (high 32), or for RET_FLT/RET_DBL the value to push on st0. */
enum { RET_INT = 0, RET_FLT = 1, RET_DBL = 2, RET_SRET = 3 };  /* SRET: a[0] is the hidden result pointer, popped by callee */
typedef uint64_t (*StubFn)(uint32_t *a);
gaddr     emu_register_stub(const char *name, StubFn fn, int ret);
void      emu_push_fpu(double v);

/* ELF loader */
typedef struct GLib GLib;
GLib     *elf_load(const char *path);
gaddr     elf_sym(GLib *lib, const char *name);
int       elf_run_init(GLib *lib);
gaddr     elf_base(GLib *lib);

typedef struct { const char *name; StubFn fn; int ret; } Imp;   /* tables end with a NULL name */

/* STLport std::string helpers (guest objects, 24 bytes) */
void        gstr_init(gaddr obj, const char *s, size_t n);
const char *gstr_get(gaddr obj);

/* modules */
extern const Imp gfx_imps[], file_imps[], audio_imps[], thread_imps[];
extern int emu_depth;
void        threads_run(void);
void        emu_dump_calls(void);
extern uint64_t thread_main_wait_us;
void        threads_tick(void);
extern void *gfx_window;                 /* SDL_Window* */
int         gfx_init(int w, int h);
void        gfx_swap(void);
int         gfx_screenshot(const char *path);
extern char files_asset_dir[1024];
FILE       *files_stream(gaddr f);
int         guest_format(char *out, size_t cap, const char *fmt, uint32_t *va);
int         launcher_prepare(char *lib, char *game, char *data, size_t cap);
int         game_run(GLib *lib, const char *game_dir, const char *data_dir);

/* imports: resolve an undefined symbol to a stub (function) or data object */
gaddr     imports_resolve(const char *name, int is_data);

#endif
